#include "RecordingManager.h"
#include "../helpers/External.h"
#include "../helpers/PersistenceManager.h"

RecordingManager::RecordingManager() : juce::Thread("Recording Thread") {
    recordingsFolder = PersistenceManager::getRecordingsFolder();
    if (!recordingsFolder.exists()) {
        recordingsFolder.createDirectory();
    }
}

RecordingManager::~RecordingManager() {
    cancelPendingUpdate();
    stopThread(10000);  // escribe lo que quedaba
    writer.reset();     // y cierra el WAV con su cabecera final
}

void RecordingManager::initialise(juce::AudioFormatManager& fmtMgr) {
    formatManager = &fmtMgr;
}

void RecordingManager::setRecordingsFolder(const juce::File& folder) {
    recordingsFolder = folder;
    if (!recordingsFolder.exists()) {
        recordingsFolder.createDirectory();
    }
}

void RecordingManager::openRecordingsFolder() {
    External::reveal(recordingsFolder);
}

juce::File RecordingManager::partFile(const juce::File& first, int part) {
    if (part <= 0) return first;
    return first.getSiblingFile(first.getFileNameWithoutExtension() + "_parte" + juce::String(part + 1)
                                + first.getFileExtension());
}

std::unique_ptr<juce::AudioFormatWriter> RecordingManager::createWriter(const juce::File& file, double rate) const {
    // FileOutputStream agregaría al final de un archivo que ya existe: nunca se reusa uno.
    if (formatManager == nullptr || file.exists()) return {};
    auto* wav = formatManager->findFormatForFileExtension("wav");
    if (wav == nullptr) return {};

    auto stream = file.createOutputStream();
    if (stream == nullptr) return {};
    // createWriterFor() solo toma posesión del stream si tiene éxito.
    std::unique_ptr<juce::AudioFormatWriter> created(wav->createWriterFor(stream.get(), rate, 2, 16, {}, 0));
    if (created != nullptr) (void) stream.release();  // ahora es del writer
    return created;
}

juce::String RecordingManager::startRecording() {
    const auto state = currentState.load();
    if (state == Paused) {
        resumeRecording();
        return {};
    }
    if (state != Idle) return {};
    jassert(formatManager != nullptr);

    const auto now = juce::Time::getCurrentTime();
    const auto targetDir = recordingsFolder.getChildFile(now.formatted("%Y"))
                                           .getChildFile(now.formatted("%m"))
                                           .getChildFile(now.formatted("%d"));
    if (auto res = targetDir.createDirectory(); res.failed())
        return TRANS("rec_error_folder") + "\n\n" + targetDir.getFullPathName() + "\n" + res.getErrorMessage();

    // Dos grabaciones en el mismo segundo (guardar y volver a grabar) no comparten archivo.
    const auto stamp = now.formatted("%Y_%m_%d_%H_%M_%S");
    auto file = targetDir.getChildFile(stamp + ".wav");
    for (int n = 2; file.exists(); ++n)
        file = targetDir.getChildFile(stamp + "-" + juce::String(n) + ".wav");

    const double rate = inputRate.load();
    auto created = createWriter(file, rate);
    if (created == nullptr)
        return TRANS("rec_error_file") + "\n\n" + file.getFullPathName();

    // Nadie escribe en el FIFO mientras el estado no sea Recording.
    fifo.reset();
    acceptedFrames = 0;
    droppedSeconds = 0.0;
    {
        const juce::ScopedLock sl(partsLock);
        parts = { Part { 0, 0.0, rate } };
        firstFile = file;
        startTime = now;
        stopErrorKey.clear();
        stopErrorFile = juce::File();
    }
    writer = std::move(created);
    writeFailed = false;
    writerPart = 0;
    writtenFrames = 0;
    lastHeaderUpdateMs = juce::Time::getMillisecondCounter();

    // El hilo de escritura arranca cuando el writer ya existe.
    currentState = Recording;
    startThread();
    sendChangeMessage();
    return {};
}

void RecordingManager::pauseRecording() {
    State expected = Recording;
    if (currentState.compare_exchange_strong(expected, Paused))
        sendChangeMessage();
}

void RecordingManager::resumeRecording() {
    State expected = Paused;
    if (currentState.compare_exchange_strong(expected, Recording))
        sendChangeMessage();
}

void RecordingManager::stopRecording() {
    const auto state = currentState.load();
    if (state == Idle || state == Saving) return;
    finish();
}

void RecordingManager::finish() {
    currentState = Saving;
    sendChangeMessage();

    stopThread(10000);  // el hilo escribe lo que quedaba en el FIFO antes de salir
    writer.reset();     // cierra el WAV: la cabecera final con el largo exacto

    if (droppedSeconds.load() > 0.0)
        juce::Logger::writeToLog("RecordingManager: " + juce::String(droppedSeconds.load(), 1)
                                 + " s were lost because the disk fell behind");
    currentState = Idle;
    sendChangeMessage();
}

void RecordingManager::fail(const juce::String& errorKey) {
    writeFailed = true;  // el hilo de escritura no lo vuelve a intentar
    {
        const juce::ScopedLock sl(partsLock);
        stopErrorKey = errorKey;
        stopErrorFile = partFile(firstFile, writerPart);
    }
    currentState = Error;
    triggerAsyncUpdate();
}

void RecordingManager::handleAsyncUpdate() {
    if (currentState == Error) finish();
}

juce::String RecordingManager::takeStopError() {
    const juce::ScopedLock sl(partsLock);
    if (stopErrorKey.isEmpty()) return {};
    auto message = TRANS(stopErrorKey);
    if (stopErrorFile != juce::File()) message << "\n\n" << stopErrorFile.getFullPathName();
    stopErrorKey.clear();
    return message;
}

void RecordingManager::prepare(double rate) {
    if (rate <= 0.0) return;
    const double previous = inputRate.exchange(rate);
    if (previous == rate) return;

    // Lo que llegue desde ahora viene a otra frecuencia: va en otra parte de la grabación.
    const auto state = currentState.load();
    if (state != Recording && state != Paused) return;
    const juce::ScopedLock sl(partsLock);
    const auto frames = acceptedFrames.load();
    size_t current = 0;
    parts.push_back({ frames, secondsAt(frames, current), rate });
    juce::Logger::writeToLog("RecordingManager: sample rate " + juce::String(previous) + " -> " + juce::String(rate)
                             + ", the recording continues in part " + juce::String((int) parts.size()));
}

void RecordingManager::pushBlock(const juce::AudioBuffer<float>& buffer, int startSample, int numSamples) {
    if (currentState.load() != Recording || numSamples <= 0) return;
    const int channels = buffer.getNumChannels();
    if (channels <= 0) return;

    // Si el disco se atrasó y el FIFO está lleno, lo que no cabe se pierde (y se cuenta).
    int start1, size1, start2, size2;
    fifo.prepareToWrite(numSamples, start1, size1, start2, size2);
    for (int ch = 0; ch < 2; ++ch) {
        const int source = juce::jmin(ch, channels - 1);
        if (size1 > 0) fifoBuffer.copyFrom(ch, start1, buffer, source, startSample, size1);
        if (size2 > 0) fifoBuffer.copyFrom(ch, start2, buffer, source, startSample + size1, size2);
    }
    const int accepted = size1 + size2;
    fifo.finishedWrite(accepted);

    acceptedFrames.store(acceptedFrames.load() + accepted);
    if (accepted < numSamples)
        droppedSeconds.store(droppedSeconds.load() + (numSamples - accepted) / inputRate.load());
}

void RecordingManager::run() {
    while (!threadShouldExit() && !writeFailed) {
        if (!writePending(512)) wait(10);
    }
    // Lo que quedaba en el FIFO.
    while (writePending(1)) {}
}

bool RecordingManager::writePending(int minimumFrames) {
    if (writeFailed || writer == nullptr) return false;
    int ready = fifo.getNumReady();
    if (ready <= 0 || ready < minimumFrames) return false;

    // Cambió la frecuencia: al llegar al primer cuadro a la frecuencia nueva, otro archivo.
    Part next;
    bool hasNext = false;
    juce::File first;
    {
        const juce::ScopedLock sl(partsLock);
        if (writerPart + 1 < (int) parts.size()) {
            next = parts[(size_t) writerPart + 1];
            hasNext = true;
            first = firstFile;
        }
    }
    if (hasNext) {
        if (writtenFrames >= next.startFrame) {
            writer.reset();  // la parte anterior queda cerrada y completa
            const auto file = partFile(first, writerPart + 1);
            writer = createWriter(file, next.rate);
            if (writer == nullptr) {
                fail("rec_error_part");  // el aviso nombra la parte que sí quedó guardada
                return false;
            }
            ++writerPart;
            lastHeaderUpdateMs = juce::Time::getMillisecondCounter();
            return true;
        }
        ready = (int) juce::jmin<juce::int64>(ready, next.startFrame - writtenFrames);
    }

    int start1, size1, start2, size2;
    fifo.prepareToRead(ready, start1, size1, start2, size2);
    bool ok = true;
    if (size1 > 0) ok = writer->writeFromAudioSampleBuffer(fifoBuffer, start1, size1);
    if (ok && size2 > 0) ok = writer->writeFromAudioSampleBuffer(fifoBuffer, start2, size2);
    fifo.finishedRead(size1 + size2);
    if (!ok) {
        fail("rec_error_write");
        return false;
    }
    writtenFrames += size1 + size2;

    // La cabecera al día: si la app se cae, el WAV abre con todo lo escrito hasta aquí.
    const auto nowMs = juce::Time::getMillisecondCounter();
    if (nowMs - lastHeaderUpdateMs >= (juce::uint32) headerUpdateMs.load()) {
        lastHeaderUpdateMs = nowMs;
        if (!writer->flush()) {
            fail("rec_error_write");
            return false;
        }
    }
    return true;
}

double RecordingManager::secondsAt(juce::int64 frames, size_t& part) const {
    part = 0;
    if (parts.empty()) return 0.0;
    for (size_t i = 1; i < parts.size(); ++i)
        if (frames >= parts[i].startFrame) part = i;
    return parts[part].startSeconds + (double) (frames - parts[part].startFrame) / parts[part].rate;
}

double RecordingManager::getRecordedSeconds() const {
    const auto frames = acceptedFrames.load();
    const juce::ScopedLock sl(partsLock);
    size_t part = 0;
    return secondsAt(frames, part);
}

juce::String RecordingManager::getDurationString() const {
    const int total = (int) getRecordedSeconds();
    return juce::String::formatted("%02d:%02d:%02d", total / 3600, (total / 60) % 60, total % 60);
}

juce::File RecordingManager::getLastRecording() const {
    const juce::ScopedLock sl(partsLock);
    return firstFile;
}

juce::Array<juce::File> RecordingManager::getRecordingFiles() const {
    const juce::ScopedLock sl(partsLock);
    juce::Array<juce::File> files;
    for (int i = 0; i < (int) parts.size(); ++i) {
        const auto file = partFile(firstFile, i);
        if (file.existsAsFile()) files.add(file);
    }
    return files;
}

juce::Time RecordingManager::getRecordingStart() const {
    const juce::ScopedLock sl(partsLock);
    return startTime;
}

RecordingManager::Position RecordingManager::getPosition() const {
    const auto frames = acceptedFrames.load();
    const juce::ScopedLock sl(partsLock);
    if (parts.empty()) return {};
    size_t part = 0;
    const double seconds = secondsAt(frames, part);
    return { partFile(firstFile, (int) part), seconds - parts[part].startSeconds, (int) part + 1 };
}
