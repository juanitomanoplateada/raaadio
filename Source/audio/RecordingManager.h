#pragma once
#include <JuceHeader.h>
#include "OutputTap.h"

// Grabación manual del aire (botón REC): lo que sale por la salida principal, después del
// limitador, en un WAV estéreo de 16 bits, en Recordings/AAAA/MM/DD/AAAA_MM_DD_HH_MM_SS.wav.
//
// El audio llega por un FIFO sin bloqueo (pushBlock, hilo de audio) y otro hilo lo escribe.
// - La cabecera del WAV se actualiza cada pocos segundos: si la app se cae, el archivo abre
//   bien y solo faltan esos últimos segundos.
// - Si la tarjeta cambia de frecuencia de muestreo, la grabación sigue en otro archivo
//   (..._parte2.wav) a la frecuencia nueva, en vez de quedar acelerada o lenta.
// - Si el disco falla (lleno, desconectado), la grabación se detiene sola, guarda lo que
//   había y lo avisa (takeStopError).
// - Si el disco se atrasa más de lo que cabe en el FIFO, lo que no cupo se cuenta
//   (getDroppedSeconds) y el contador muestra solo lo que de verdad quedó grabado.
class RecordingManager : public juce::ChangeBroadcaster, public OutputTap,
                         private juce::Thread, private juce::AsyncUpdater {
public:
    RecordingManager();
    ~RecordingManager() override;

    enum State {
        Idle,
        Recording,
        Paused,
        Saving,
        Error  // el disco falló: en un momento queda en Idle con el archivo cerrado
    };

    void initialise(juce::AudioFormatManager& formatManager);

    // OutputTap. prepare() llega con el audio detenido (al abrir o cambiar la tarjeta).
    void prepare(double sampleRate) override;
    void pushBlock(const juce::AudioBuffer<float>& buffer, int startSample, int numSamples) override;

    // Empieza (o reanuda, si estaba en pausa). Devuelve el error, ya traducido, o vacío.
    juce::String startRecording();
    void pauseRecording();
    void resumeRecording();
    void stopRecording();  // escribe lo pendiente y cierra el archivo

    State getState() const { return currentState; }
    double getRecordedSeconds() const;  // lo que ya está en la grabación (la actual o la última)
    double getDroppedSeconds() const { return droppedSeconds.load(); }  // lo que no alcanzó a escribirse
    juce::String getDurationString() const;

    juce::File getLastRecording() const;               // primer archivo de la grabación actual o la última
    juce::Array<juce::File> getRecordingFiles() const; // todos sus archivos (más de uno si cambió la frecuencia)
    juce::Time getRecordingStart() const;

    // Dónde va la grabación en este momento: el archivo y los segundos dentro de él.
    struct Position { juce::File file; double seconds = 0.0; int part = 1; };  // part: 1 = el primer archivo, 2 = _parte2...
    Position getPosition() const;

    // Si la grabación se detuvo sola, por qué (traducido y con el archivo). Se entrega una vez.
    juce::String takeStopError();

    void openRecordingsFolder();
    void setRecordingsFolder(const juce::File& folder);

    // Archivo de la parte part (0 = el primero) de la grabación que empezó en first.
    static juce::File partFile(const juce::File& first, int part);

    // Cada cuánto se actualiza la cabecera del WAV (las pruebas lo acortan).
    void setHeaderUpdateInterval(int milliseconds) { headerUpdateMs = milliseconds; }

    static constexpr int fifoFrames = 1 << 19;  // ~11 s a 44.1 kHz, ~5 s a 96 kHz

private:
    void run() override;                   // hilo de escritura
    void handleAsyncUpdate() override;     // tras un error del disco, cierra en el hilo de mensajes
    bool writePending(int minimumFrames);  // false si no escribió nada (o falló)
    void fail(const juce::String& errorKey);
    void finish();
    std::unique_ptr<juce::AudioFormatWriter> createWriter(const juce::File& file, double rate) const;

    juce::AudioFormatManager* formatManager = nullptr;
    std::atomic<State> currentState { Idle };

    juce::AbstractFifo fifo { fifoFrames };
    juce::AudioBuffer<float> fifoBuffer { 2, fifoFrames };

    // Los escribe solo el hilo de audio (y startRecording, antes de grabar). Se cuentan
    // cuadros enteros: sumar segundos en coma flotante bloque a bloque se iría desviando.
    std::atomic<juce::int64> acceptedFrames { 0 };
    std::atomic<double> droppedSeconds { 0.0 };
    std::atomic<double> inputRate { 44100.0 };

    // Cada cambio de frecuencia empieza una parte. Las agrega prepare(), las leen el hilo de
    // escritura y el de mensajes.
    struct Part { juce::int64 startFrame = 0; double startSeconds = 0.0; double rate = 44100.0; };
    std::vector<Part> parts;
    // Con partsLock: segundos de grabación hasta el cuadro frames, y en qué parte cae.
    double secondsAt(juce::int64 frames, size_t& part) const;
    juce::File firstFile;
    juce::Time startTime;
    juce::String stopErrorKey;
    juce::File stopErrorFile;
    mutable juce::CriticalSection partsLock;

    // Solo el hilo de escritura (y startRecording / finish, con ese hilo detenido).
    std::atomic<bool> writeFailed { false };
    std::unique_ptr<juce::AudioFormatWriter> writer;
    int writerPart = 0;
    juce::int64 writtenFrames = 0;
    juce::uint32 lastHeaderUpdateMs = 0;

    juce::File recordingsFolder;
    std::atomic<int> headerUpdateMs { 5000 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RecordingManager)
};
