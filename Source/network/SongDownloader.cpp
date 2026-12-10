#include "SongDownloader.h"
#include "LinkDownload.h"
#include "OnlineMetadata.h"
#include "../library/AudioConverter.h"

namespace {
    const std::string pausedUntilKey = "downloads.pausedUntil";
    const std::string pauseReasonKey = "downloads.pauseReason";
    const std::string lastUpdateKey = "downloads.lastUpdate";
    const std::string acknowledgedKey = "downloads.acknowledged";
    const std::string linksAcknowledgedKey = "downloads.linksAcknowledged";

    // Una canción de la fila, para guardarla.
    std::string queueData(const SongSearch::Track& track, const SongSearch::Video& video) {
        auto* data = new juce::DynamicObject();
        data->setProperty("track", SongSearch::toVar(track));
        data->setProperty("video", SongSearch::toVar(video));
        return juce::JSON::toString(juce::var(data), true).toStdString();
    }

    // Lo último que yt-dlp dijo de un error, sin el prefijo.
    juce::String lastError(const juce::StringArray& lines) {
        for (int i = lines.size(); --i >= 0;)
            if (lines[i].startsWith("ERROR:")) return lines[i].fromFirstOccurrenceOf("ERROR:", false, false).trim();
        return lines.isEmpty() ? juce::String() : lines[lines.size() - 1].trim();
    }
}

SongDownloader::SongDownloader(MusicLibrary& lib) : SongDownloader(lib, Services{}) {}

SongDownloader::SongDownloader(MusicLibrary& lib, Services s)
    : juce::Thread("Song Downloader"), library(lib), services(std::move(s))
{
    if (!services.transport) services.transport = &HttpTransport::send;
    if (!services.fetch) services.fetch = &HttpTransport::downloadToFile;
    if (!services.run) services.run = [](const juce::StringArray& c, const ProcessRunner::LineCallback& l, const ProcessRunner::StopCheck& s) {
        return ProcessRunner::run(c, l, s);
    };
    if (services.toolsFolder == juce::File()) services.toolsFolder = DownloadTools::defaultFolder();
    if (services.workFolder == juce::File())
        services.workFolder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("RAAADIO-descargas");
    if (!services.pathVariable.has_value()) services.pathVariable = juce::SystemStats::getEnvironmentVariable("PATH", {});

    findTools();
    // Una pausa pedida por YouTube sigue aunque se haya cerrado el programa.
    const auto until = getSetting(pausedUntilKey).getLargeIntValue();
    if (until > juce::Time::currentTimeMillis()) {
        status.pausedUntil = juce::Time(until);
        status.pauseReason = SongDownload::problemFromKey(getSetting(pauseReasonKey));
    }
    restoreQueue();
    startThread(juce::Thread::Priority::low);
}

void SongDownloader::restoreQueue() {
    // Lo que quedó en la fila al cerrar el programa (la que se estaba bajando vuelve a empezar).
    const auto savedGroups = library.withDatabase([](Database& db) {
        db.removeFinishedDownloadGroups();
        return db.getDownloadGroups();
    });
    const auto rows = library.withDatabase([](Database& db) { return db.getQueuedDownloads(); });
    const juce::ScopedLock sl(lock);
    for (const auto& g : savedGroups)
        groups.push_back({ g.id, juce::String::fromUTF8(g.name.c_str()), g.batch });
    for (const auto& row : rows) {
        const auto data = juce::JSON::parse(juce::String::fromUTF8(row.data.c_str()));
        Job j;
        j.track = SongSearch::trackFromVar(data["track"]);
        j.video = SongSearch::videoFromVar(data["video"]);
        if (j.track.title.isEmpty() || (j.video.id.isNotEmpty() && !SongDownload::isValidVideoId(j.video.id))) {
            library.withDatabase([&row](Database& db) { return db.removeQueuedDownload(row.id); });
            continue;
        }
        j.id = nextJobId++;
        j.groupId = row.groupId;
        j.queueRow = row.id;
        jobs.push_back(j);
    }
}

void SongDownloader::forgetQueued(const Job& j) {
    if (j.queueRow <= 0) return;
    const int row = j.queueRow;
    library.withDatabase([row](Database& db) { return db.removeQueuedDownload(row); });
}

SongDownloader::~SongDownloader() {
    signalThreadShouldExit();  // la descarga en curso se cancela (ProcessRunner cierra yt-dlp y FFmpeg)
    notify();
    stopThread(20000);
}

//==============================================================================
// Ajustes y herramientas

juce::String SongDownloader::getSetting(const std::string& key) {
    return juce::String::fromUTF8(library.withDatabase([&key](Database& db) { return db.getSetting(key); }).c_str());
}

void SongDownloader::setSetting(const std::string& key, const juce::String& value) {
    const auto v = value.toStdString();
    library.withDatabase([&](Database& db) { return db.setSetting(key, v); });
}

bool SongDownloader::isAcknowledged(bool links) { return getSetting(links ? linksAcknowledgedKey : acknowledgedKey) == "1"; }
void SongDownloader::acknowledge(bool links) { setSetting(links ? linksAcknowledgedKey : acknowledgedKey, "1"); }

void SongDownloader::findTools() {
    const auto found = DownloadTools::find(services.toolsFolder, *services.pathVariable);
    const juce::ScopedLock sl(lock);
    tools = found;
    status.toolsReady = found.ready();
}

DownloadTools::Paths SongDownloader::getTools() const {
    const juce::ScopedLock sl(lock);
    return tools;
}

std::vector<DownloadTools::Asset> SongDownloader::getMissingTools() const {
    return DownloadTools::missing(getTools(), services.toolsFolder);
}

void SongDownloader::installTools(const juce::StringArray& only) {
    {
        const juce::ScopedLock sl(lock);
        if (status.installing) return;
        status.installing = true;
        status.installError = {};
        status.installErrorStep = {};
        status.installProgress = 0.0;
        installOnly = only;
    }
    installRequested = true;
    notify();
    sendChangeMessage();
}

void SongDownloader::runInstall() {
    auto fail = [this](const juce::String& error, const juce::String& step) {
        {
            const juce::ScopedLock sl(lock);
            status.installing = false;
            status.installError = error;
            status.installErrorStep = step;
        }
        sendChangeMessage();
    };

    juce::StringArray only;
    { const juce::ScopedLock sl(lock); only = installOnly; }
    auto wanted = [&only](const DownloadTools::Asset& asset) { return only.isEmpty() || only.contains(asset.name); };

    services.toolsFolder.createDirectory();
    for (const auto& asset : DownloadTools::missing(getTools(), services.toolsFolder)) {
        if (!wanted(asset)) continue;
        {
            const juce::ScopedLock sl(lock);
            status.installStep = asset.name;
            status.installProgress = 0.0;
        }
        sendChangeMessage();

        // El SHA-256 publicado junto al programa: si no coincide, no se usa.
        HttpTransport::Request request { asset.checksumUrl, {}, "User-Agent: " + OnlineMetadata::userAgent() };
        const auto sums = services.transport(request);
        const auto expected = sums.status == 200 ? DownloadTools::findSha256(sums.body, asset.checksumName) : juce::String();
        if (expected.isEmpty()) return fail(sums.status == 200 ? "checksum" : "download", asset.name);

        const auto temp = services.toolsFolder.getChildFile("descargando-" + asset.url.fromLastOccurrenceOf("/", false, false));
        double shown = -2.0;
        const bool fetched = services.fetch(asset.url, temp, [this, &shown](double progress) {
            if (std::abs(progress - shown) >= 0.01) {
                shown = progress;
                { const juce::ScopedLock sl(lock); status.installProgress = progress; }
                sendChangeMessage();
            }
            return !threadShouldExit();
        });
        if (!fetched || threadShouldExit()) {
            temp.deleteFile();
            return fail(threadShouldExit() ? juce::String() : juce::String("download"), asset.name);
        }
        if (juce::SHA256(temp).toHexString().toLowerCase() != expected) {
            temp.deleteFile();
            return fail("checksum", asset.name);
        }

        bool placed;
        if (asset.zip) {
            placed = DownloadTools::extract(temp, asset) > 0;
            temp.deleteFile();
        } else {
            asset.destination.deleteFile();
            placed = temp.moveFileTo(asset.destination);
        }
        if (!placed) return fail("extract", asset.name);
    }

    findTools();
    bool stillMissing = false;
    for (const auto& asset : DownloadTools::missing(getTools(), services.toolsFolder))
        stillMissing = stillMissing || (!only.isEmpty() && wanted(asset));
    {
        const juce::ScopedLock sl(lock);
        status.installing = false;
        status.installStep = {};
        if (only.isEmpty() ? !status.toolsReady : stillMissing) status.installError = "extract";
    }
    sendChangeMessage();
    notify();  // si había canciones esperando las herramientas
}

void SongDownloader::maybeUpdateYtDlp() {
    // YouTube cambia seguido y un yt-dlp viejo deja de funcionar: una vez al día se actualiza
    // (solo el de RAAADIO; el que el usuario instaló por su cuenta lo maneja él).
    const auto t = getTools();
    if (!t.managedYtDlp) return;
    const auto last = getSetting(lastUpdateKey).getLargeIntValue();
    const auto now = juce::Time::currentTimeMillis();
    if (last > 0 && now - last < 24LL * 60 * 60 * 1000) return;
    setSetting(lastUpdateKey, juce::String(now));
    services.run(SongDownload::updateArguments(t), [](const juce::String&) {}, [this] { return threadShouldExit(); });
}

//==============================================================================
// Fila

SongDownloader::Job* SongDownloader::job(int jobId) {
    for (auto& j : jobs)
        if (j.id == jobId) return &j;
    return nullptr;
}

int SongDownloader::enqueue(const SongSearch::Track& track, const SongSearch::Video& video, int groupId) {
    // Sin video se busca a su turno; con uno, tiene que ser un id de YouTube (no otro argumento).
    if (video.id.isNotEmpty() && !SongDownload::isValidVideoId(video.id)) return 0;
    if (track.title.isEmpty() && track.titleShort.isEmpty()) return 0;
    {
        const juce::ScopedLock sl(lock);
        for (const auto& j : jobs)
            if (j.kind == Kind::Song && !j.isFinished()
                && (j.track.id == track.id || (video.id.isNotEmpty() && j.video.id == video.id))) return 0;
    }

    // Guardada, para que siga aunque se cierre el programa.
    const auto json = queueData(track, video);
    const int row = library.withDatabase([groupId, &json](Database& db) { return db.addQueuedDownload(juce::jmax(0, groupId), json); });

    int id = 0;
    {
        const juce::ScopedLock sl(lock);
        Job j;
        j.id = id = nextJobId++;
        j.track = track;
        j.video = video;
        j.groupId = juce::jmax(0, groupId);
        j.queueRow = juce::jmax(0, row);
        jobs.push_back(j);
    }
    notify();
    sendChangeMessage();
    return id;
}

int SongDownloader::startGroup(const juce::String& name) {
    const auto text = name.trim().isNotEmpty() ? name.trim() : juce::String("YouTube");
    int id = library.withDatabase([&text](Database& db) { return db.addDownloadGroup(text.toStdString()); });
    const juce::ScopedLock sl(lock);
    if (id <= 0) id = nextLocalGroup++;
    groups.push_back({ id, text, 0 });
    return id;
}

std::optional<SongDownloader::Group> SongDownloader::getGroup(int groupId) const {
    const juce::ScopedLock sl(lock);
    for (const auto& g : groups)
        if (g.id == groupId) return g;
    return std::nullopt;
}

void SongDownloader::cancelGroup(int groupId) {
    if (groupId <= 0) return;
    std::vector<Job> forget;
    {
        const juce::ScopedLock sl(lock);
        for (auto& j : jobs) {
            if (j.groupId != groupId || j.isFinished()) continue;
            if (j.state == State::Queued) {
                j.state = State::Cancelled;
                forget.push_back(j);
                j.queueRow = 0;
            } else {
                cancelRequested.insert(j.id);  // la que se está bajando se cancela en su hilo
            }
        }
    }
    for (const auto& j : forget) forgetQueued(j);
    notify();
    sendChangeMessage();
}

int SongDownloader::readList(const juce::String& url, const ProcessRunner::LineCallback& onLine,
                             const ProcessRunner::StopCheck& shouldStop) {
    const auto t = getTools();
    if (!t.ready()) return ProcessRunner::couldNotStart;
    if (getStatus().pausedUntil > juce::Time::getCurrentTime()) return SongLists::youTubePaused;
    return services.run(SongLists::listArguments(t, url), onLine, shouldStop);
}

int SongDownloader::enqueueLink(const juce::String& pasted) {
    const auto url = LinkDownload::normalise(pasted);
    if (url.isEmpty()) return 0;
    int id = 0;
    {
        const juce::ScopedLock sl(lock);
        for (const auto& j : jobs)
            if (j.kind == Kind::Temporary && !j.isFinished() && j.url == url) return 0;
        Job j;
        j.id = id = nextJobId++;
        j.kind = Kind::Temporary;
        j.url = url;
        j.site = LinkDownload::siteName(url);
        jobs.push_back(j);
    }
    notify();
    sendChangeMessage();
    return id;
}

void SongDownloader::cancel(int jobId) {
    std::optional<Job> forget;
    {
        const juce::ScopedLock sl(lock);
        auto* j = job(jobId);
        if (j == nullptr || j->isFinished()) return;
        if (j->state == State::Queued) {
            j->state = State::Cancelled;  // la que corre se cancela en su hilo
            forget = *j;
            j->queueRow = 0;
        } else {
            cancelRequested.insert(jobId);
        }
    }
    if (forget.has_value()) forgetQueued(*forget);
    notify();
    sendChangeMessage();
}

void SongDownloader::retry(int jobId) {
    std::optional<Job> save;
    {
        const juce::ScopedLock sl(lock);
        auto* j = job(jobId);
        if (j == nullptr || (j->state != State::Failed && j->state != State::Cancelled)) return;
        j->state = State::Queued;
        j->progress = 0.0;
        j->problem = SongDownload::Problem::None;
        j->detail = {};
        if (j->kind == Kind::Song && j->queueRow <= 0) save = *j;
    }
    if (save.has_value()) {
        // Vuelve a la fila guardada.
        const auto json = queueData(save->track, save->video);
        const int group = save->groupId;
        const int row = library.withDatabase([group, &json](Database& db) { return db.addQueuedDownload(group, json); });
        const juce::ScopedLock sl(lock);
        if (auto* j = job(jobId)) j->queueRow = juce::jmax(0, row);
    }
    notify();
    sendChangeMessage();
}

void SongDownloader::clearFinished() {
    {
        const juce::ScopedLock sl(lock);
        jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.isFinished(); }), jobs.end());
    }
    sendChangeMessage();
}

std::vector<SongDownloader::Job> SongDownloader::getJobs() const {
    const juce::ScopedLock sl(lock);
    return jobs;
}

std::vector<SongDownloader::Job> SongDownloader::getJobs(Kind kind) const {
    const juce::ScopedLock sl(lock);
    std::vector<Job> result;
    for (const auto& j : jobs)
        if (j.kind == kind) result.push_back(j);
    return result;
}

std::optional<SongDownloader::Job> SongDownloader::jobForTrack(juce::int64 deezerId) const {
    const juce::ScopedLock sl(lock);
    for (auto it = jobs.rbegin(); it != jobs.rend(); ++it)
        if (it->kind == Kind::Song && it->track.id == deezerId) return *it;
    return std::nullopt;
}

SongDownloader::Status SongDownloader::getStatus() const {
    const juce::ScopedLock sl(lock);
    auto s = status;
    s.queued = s.finished = 0;
    for (const auto& j : jobs) {
        if (j.kind != Kind::Song) continue;
        if (j.state == State::Queued) ++s.queued;
        if (j.isFinished()) ++s.finished;
    }
    if (s.pausedUntil <= juce::Time::getCurrentTime()) s.pausedUntil = juce::Time();
    return s;
}

void SongDownloader::setState(int jobId, State state, double progress) {
    {
        const juce::ScopedLock sl(lock);
        if (auto* j = job(jobId)) {
            j->state = state;
            if (progress > -2.0) j->progress = progress;
        }
    }
    sendChangeMessage();
}

bool SongDownloader::isCancelRequested(int jobId) const {
    const juce::ScopedLock sl(lock);
    return cancelRequested.count(jobId) > 0;
}

void SongDownloader::pauseFor(SongDownload::Problem problem) {
    const auto until = juce::Time::getCurrentTime() + juce::RelativeTime::minutes(SongDownload::pauseMinutes(problem));
    setSetting(pausedUntilKey, juce::String(until.toMilliseconds()));
    setSetting(pauseReasonKey, SongDownload::problemKey(problem));
    const juce::ScopedLock sl(lock);
    status.pausedUntil = until;
    status.pauseReason = problem;
}

void SongDownloader::recentStarts(juce::Array<juce::Time>& youtube, juce::Time& latestAny) {
    const auto rows = library.withDatabase([](Database& db) { return db.getDownloadStartsSince(60); });
    youtube.clear();
    latestAny = juce::Time();
    for (const auto& r : rows) {
        const auto started = parseLocalTimestamp(r.startedAt);
        if (LinkDownload::isYouTube(juce::String::fromUTF8(r.videoId.c_str()))) youtube.add(started);
        if (started > latestAny) latestAny = started;
    }
}

int SongDownloader::pickNextJob(int& waitSeconds) {
    struct Candidate { int id; bool youtube; };
    std::vector<Candidate> queued;
    juce::Time pausedUntil;
    {
        const juce::ScopedLock sl(lock);
        for (const auto& j : jobs)
            if (j.state == State::Queued)
                queued.push_back({ j.id, j.kind == Kind::Song || LinkDownload::isYouTube(j.url) });
        pausedUntil = status.pausedUntil;
    }
    waitSeconds = 0;
    if (queued.empty()) return 0;

    // YouTube: pausa pedida, pausa desde su última descarga y tope por hora. Los demás sitios:
    // solo la pausa desde la última descarga, de donde sea (un saludo no espera a que YouTube
    // vuelva a dejar bajar canciones).
    const auto now = juce::Time::getCurrentTime();
    juce::Array<juce::Time> youtubeStarts;
    juce::Time latestAny;
    recentStarts(youtubeStarts, latestAny);
    const int gap = services.minGapSeconds + jitterSeconds;
    juce::Array<juce::Time> latestOnly;
    if (latestAny.toMilliseconds() > 0) latestOnly.add(latestAny);

    int soonest = std::numeric_limits<int>::max();
    for (const auto& c : queued) {
        int wait;
        if (c.youtube)
            wait = now < pausedUntil ? (int) std::ceil((pausedUntil - now).inSeconds())
                                     : SongDownload::secondsToWait(youtubeStarts, now, gap);
        else
            wait = SongDownload::secondsToWait(latestOnly, now, gap);
        if (wait <= 0) return c.id;
        soonest = juce::jmin(soonest, wait);
    }
    waitSeconds = soonest;
    return 0;
}

void SongDownloader::run() {
    services.workFolder.deleteRecursively();  // lo que quedó de una sesión anterior

    while (!threadShouldExit()) {
        if (installRequested.exchange(false)) {
            runInstall();
            continue;
        }

        {
            const juce::ScopedLock sl(lock);
            status.nextStart = juce::Time();
        }

        // El ritmo: si YouTube pidió esperar, lo de YouTube espera (sin fallar); y entre una
        // descarga y otra, una pausa (con algo de azar) y el tope por hora.
        int waitSeconds = 0;
        const int next = pickNextJob(waitSeconds);
        if (next == 0) {
            if (waitSeconds <= 0) {
                wait(-1);  // nada en la fila
                continue;
            }
            const auto now = juce::Time::getCurrentTime();
            juce::Time pausedUntil;
            {
                const juce::ScopedLock sl(lock);
                pausedUntil = status.pausedUntil;
                if (now >= pausedUntil) status.nextStart = now + juce::RelativeTime::seconds(waitSeconds);
            }
            sendChangeMessage();
            // De a un minuto como mucho: un enlace nuevo, o el fin de la pausa, se atienden pronto.
            wait(juce::jmin(60000, waitSeconds * 1000 + 100));
            continue;
        }

        if (!getTools().ready()) {
            finishJob(next, -1, State::Failed, SongDownload::Problem::Tools, {}, -1);
            continue;
        }
        maybeUpdateYtDlp();
        if (threadShouldExit()) break;
        jitterSeconds = services.maxJitterSeconds > 0 ? random.nextInt(services.maxJitterSeconds + 1) : 0;
        bool link;
        {
            const juce::ScopedLock sl(lock);
            const auto* j = job(next);
            link = j != nullptr && j->kind == Kind::Temporary;
        }
        if (link) runLinkJob(next);
        else runJob(next);
    }
}

void SongDownloader::finishJob(int jobId, int recordId, State state, SongDownload::Problem problem, const juce::String& detail, int trackId) {
    std::optional<Job> forget;
    {
        const juce::ScopedLock sl(lock);
        // Se cierra el programa (no la canceló el operador): sigue en la fila guardada.
        const bool closing = threadShouldExit() && cancelRequested.count(jobId) == 0;
        if (auto* j = job(jobId)) {
            j->state = state;
            j->problem = problem;
            j->detail = detail;
            j->trackId = trackId;
            if (state == State::Done || state == State::Duplicate) j->progress = 1.0;
            // Terminó, falló o la canceló el operador: ya no hace falta guardarla. Si YouTube
            // pidió esperar (vuelve a la fila), sí.
            if (j->kind == Kind::Song && state != State::Queued && !closing && j->queueRow > 0) {
                forget = *j;
                j->queueRow = 0;
            }
        }
        cancelRequested.erase(jobId);
        if (status.activeJob == jobId) status.activeJob = 0;
    }
    if (forget.has_value()) forgetQueued(*forget);
    if (recordId > 0) {
        const auto dbStatus = state == State::Done ? Database::DownloadStatus::Done
                            : state == State::Duplicate ? Database::DownloadStatus::Duplicate
                            : state == State::Cancelled ? Database::DownloadStatus::Cancelled : Database::DownloadStatus::Failed;
        const auto error = (SongDownload::problemKey(problem) + (detail.isNotEmpty() ? ": " + detail : juce::String())).toStdString();
        library.withDatabase([&](Database& db) { return db.finishDownload(recordId, dbStatus, trackId, error); });
    }
    sendChangeMessage();
}

bool SongDownloader::findVideoFor(int jobId, Job& current) {
    // Como la búsqueda de la ventana: YouTube Music y, si no coincide, YouTube. Solo se baja si
    // coincide bien; si no, el operador elige el video a mano.
    auto ask = [this](const HttpTransport::Request& r, bool music, std::vector<SongSearch::Video>& found, juce::String& e) {
        if (threadShouldExit()) return false;
        auto request = r;
        request.headers = "User-Agent: " + OnlineMetadata::userAgent() + (r.headers.isNotEmpty() ? "\r\n" + r.headers : juce::String());
        const auto response = services.transport(request);
        if (response.status == 429) {
            e = "youtube_wait";
            return false;
        }
        if (response.status != 200) {
            e = response.status == 0 ? juce::String("offline") : "http " + juce::String(response.status);
            return false;
        }
        auto parsed = music ? SongSearch::parseYouTubeMusicSearch(response.body) : SongSearch::parseYouTubeSearch(response.body);
        found.insert(found.end(), parsed.begin(), parsed.end());
        return true;
    };
    juce::String error;
    const auto videos = SongSearch::findVideos(current.track, services.language, ask, error, 3);

    if (threadShouldExit() || isCancelRequested(jobId)) {
        finishJob(jobId, -1, State::Cancelled, SongDownload::Problem::None, {}, -1);
        return false;
    }
    if (error == "youtube_wait") {
        // Como con las descargas: la fila se para y la canción espera su turno.
        pauseFor(SongDownload::Problem::RateLimited);
        finishJob(jobId, -1, State::Queued, SongDownload::Problem::RateLimited, "HTTP 429", -1);
        return false;
    }
    if (videos.empty() || videos.front().score < SongSearch::goodMatch) {
        const auto problem = videos.empty() && error.isNotEmpty() ? SongDownload::Problem::Network : SongDownload::Problem::NoMatch;
        finishJob(jobId, -1, State::Failed, problem, error, -1);
        return false;
    }
    current.video = videos.front();
    {
        const juce::ScopedLock sl(lock);
        if (auto* j = job(jobId)) j->video = current.video;
    }
    sendChangeMessage();
    return true;
}

void SongDownloader::runJob(int jobId) {
    Job current;
    {
        const juce::ScopedLock sl(lock);
        auto* j = job(jobId);
        if (j == nullptr) return;
        j->state = State::Downloading;
        j->progress = 0.0;
        current = *j;
        status.activeJob = jobId;
    }
    sendChangeMessage();

    // Una canción de un álbum que todavía no tiene video: se busca ahora.
    if (current.video.id.isEmpty() && !findVideoFor(jobId, current)) return;

    const auto videoId = current.video.id;
    const int recordId = library.withDatabase([&](Database& db) {
        return db.startDownload(videoId.toStdString(), (long long) current.track.id, current.track.artist.toStdString(),
                                current.track.title.toStdString());
    });

    const auto folder = services.workFolder.getChildFile(juce::String(jobId));
    folder.deleteRecursively();
    folder.createDirectory();

    juce::String finalPath;
    juce::StringArray output;  // las últimas líneas, para saber qué falló
    double shown = 0.0;
    const int code = services.run(SongDownload::arguments(getTools(), videoId, folder), [&](const juce::String& line) {
        const auto progress = SongDownload::parseProgress(line);
        if (progress >= 0.0) {
            if (progress - shown >= 0.01 || (progress >= 1.0 && shown < 1.0)) {
                shown = progress;
                setState(jobId, State::Downloading, progress);
            }
            return;
        }
        if (const auto path = SongDownload::parseFinalPath(line); path.isNotEmpty()) finalPath = path;
        output.add(line);
        if (output.size() > 40) output.remove(0);
    }, [this, jobId] { return threadShouldExit() || isCancelRequested(jobId); });

    auto cleanUp = [&folder] { folder.deleteRecursively(); };

    if (code == ProcessRunner::stopped) {
        cleanUp();
        finishJob(jobId, recordId, State::Cancelled, SongDownload::Problem::None, {}, -1);
        return;
    }

    auto mp3 = finalPath.isNotEmpty() ? juce::File(finalPath) : folder.getChildFile(videoId + ".mp3");
    if (code != 0 || !mp3.existsAsFile()) {
        cleanUp();
        const auto text = output.joinIntoString("\n");
        auto problem = code == ProcessRunner::couldNotStart ? SongDownload::Problem::Tools
                     : code == ProcessRunner::timedOut ? SongDownload::Problem::Network
                     : SongDownload::classify(text);
        if (problem == SongDownload::Problem::None) problem = SongDownload::Problem::Other;

        if (SongDownload::pauseMinutes(problem) > 0) {
            // YouTube pidió esperar: se para la fila y esta canción vuelve a esperar su turno.
            pauseFor(problem);
            finishJob(jobId, recordId, State::Queued, problem, lastError(output), -1);
            return;
        }
        finishJob(jobId, recordId, State::Failed, problem, lastError(output), -1);
        return;
    }

    // Etiquetas con los datos de Deezer y el nombre con el que entra a la biblioteca.
    setState(jobId, State::Importing, 1.0);
    TagWriter::writeMp3(mp3, SongDownload::tagsFor(current.track, videoId));
    const auto named = folder.getChildFile(SongDownload::fileName(current.track) + ".mp3");
    if (mp3 != named && mp3.moveFileTo(named)) mp3 = named;

    // Suelta, en un lote propio; de un álbum o una playlist, en el lote del grupo.
    juce::String source = "YouTube: " + current.track.artist + " - " + current.track.title;
    int batch = 0, files = 1;
    if (current.groupId > 0) {
        const juce::ScopedLock sl(lock);
        for (const auto& g : groups)
            if (g.id == current.groupId) {
                source = "YouTube: " + g.name;
                batch = g.batch;
            }
        files = 0;
        for (const auto& j : jobs) files += j.groupId == current.groupId ? 1 : 0;
    }
    const int batchBefore = batch;
    const auto imported = library.importDownloaded(mp3, source, current.track.isrc, &batch, files);
    cleanUp();
    if (current.groupId > 0 && batch > 0 && batch != batchBefore) {
        {
            const juce::ScopedLock sl(lock);
            for (auto& g : groups)
                if (g.id == current.groupId) g.batch = batch;
        }
        const int group = current.groupId;
        library.withDatabase([group, batch](Database& db) { return db.setDownloadGroupBatch(group, batch); });
    }

    switch (imported.result) {
        case MusicLibrary::ImportResult::Added:
            finishJob(jobId, recordId, State::Done, SongDownload::Problem::None, {}, imported.trackId);
            break;
        case MusicLibrary::ImportResult::Duplicate:
            finishJob(jobId, recordId, State::Duplicate, SongDownload::Problem::None, {}, -1);
            break;
        case MusicLibrary::ImportResult::Failed:
        case MusicLibrary::ImportResult::NeedsFfmpeg:  // un MP3: no pasa
            finishJob(jobId, recordId, State::Failed, SongDownload::Problem::Other, "import", -1);
            break;
    }
}

void SongDownloader::runLinkJob(int jobId) {
    Job current;
    {
        const juce::ScopedLock sl(lock);
        auto* j = job(jobId);
        if (j == nullptr) return;
        j->state = State::Downloading;
        j->progress = 0.0;
        current = *j;
        status.activeJob = jobId;
    }
    sendChangeMessage();

    const auto url = current.url;
    const bool youtube = LinkDownload::isYouTube(url);
    const int recordId = library.withDatabase([&](Database& db) {
        return db.startDownload(url.toStdString(), 0, current.site.toStdString(), {});
    });

    const auto folder = services.workFolder.getChildFile(juce::String(jobId));
    folder.deleteRecursively();
    folder.createDirectory();
    auto cleanUp = [&folder] { folder.deleteRecursively(); };
    auto stopRequested = [this, jobId] { return threadShouldExit() || isCancelRequested(jobId); };

    juce::String finalPath, title, author;
    juce::StringArray output;  // las últimas líneas, para saber qué falló
    double shown = 0.0;
    const auto tools = getTools();
    const int code = services.run(LinkDownload::arguments(tools, url, folder), [&](const juce::String& line) {
        const auto progress = SongDownload::parseProgress(line);
        if (progress >= 0.0) {
            // En 1 se está convirtiendo: eso se avisa al empezar FFmpeg.
            if (progress - shown >= 0.01 && progress < 1.0) {
                shown = progress;
                setState(jobId, State::Downloading, progress);
            }
            return;
        }
        if (const auto t = LinkDownload::parseTitle(line); t.isNotEmpty()) {
            title = t;
            {
                const juce::ScopedLock sl(lock);
                if (auto* j = job(jobId)) j->title = LinkDownload::cleanTitle(title, {}, current.site);
            }
            sendChangeMessage();
            return;
        }
        if (const auto a = LinkDownload::parseAuthor(line); a.isNotEmpty()) { author = a; return; }
        if (const auto path = LinkDownload::parseFinalPath(line); path.isNotEmpty()) { finalPath = path; return; }
        output.add(line);
        if (output.size() > 40) output.remove(0);
    }, stopRequested);

    if (code == ProcessRunner::stopped) {
        cleanUp();
        finishJob(jobId, recordId, State::Cancelled, SongDownload::Problem::None, {}, -1);
        return;
    }

    // Lo bajado: la ruta que imprimió yt-dlp o, si no la dijo, el único archivo de la carpeta.
    juce::File downloaded(finalPath);
    if (finalPath.isEmpty() || !downloaded.existsAsFile()) {
        downloaded = juce::File();
        for (const auto& f : folder.findChildFiles(juce::File::findFiles, false))
            if (!f.hasFileExtension("part;ytdl;tmp")) downloaded = f;
    }
    if (code != 0 || !downloaded.existsAsFile()) {
        cleanUp();
        const auto text = output.joinIntoString("\n");
        auto problem = code == ProcessRunner::couldNotStart ? SongDownload::Problem::Tools
                     : code == ProcessRunner::timedOut ? SongDownload::Problem::Network
                     : LinkDownload::classify(text);
        // Código 0 sin archivo: yt-dlp lo saltó (el filtro de lo que está en vivo).
        if (problem == SongDownload::Problem::None) problem = code == 0 ? SongDownload::Problem::NoAudio : SongDownload::Problem::Other;

        if (youtube && SongDownload::pauseMinutes(problem) > 0) {
            // YouTube pidió esperar: como con las canciones, la fila de YouTube se detiene y el
            // enlace vuelve a esperar su turno. Otro sitio que pide esperar falla: se reintenta a mano.
            pauseFor(problem);
            finishJob(jobId, recordId, State::Queued, problem, lastError(output), -1);
            return;
        }
        finishJob(jobId, recordId, State::Failed, problem, lastError(output), -1);
        return;
    }

    // A MP3 con FFmpeg (AudioConverter: el mismo de la importación), salvo que ya lo sea.
    setState(jobId, State::Downloading, 1.0);
    const auto name = LinkDownload::cleanTitle(title, author, current.site);
    auto mp3 = folder.getChildFile(MusicLibrary::makeSafeFileName(name) + ".mp3");
    if (downloaded.hasFileExtension("mp3")) {
        if (downloaded != mp3 && !downloaded.moveFileTo(mp3)) mp3 = downloaded;
    } else {
        AudioConverter::Services convert;
        convert.findFfmpeg = [tools] {
            const auto ffmpeg = tools.ffmpegFolder.getChildFile(DownloadTools::Paths::exe("ffmpeg"));
            return ffmpeg.existsAsFile() ? ffmpeg : juce::File();
        };
        convert.run = services.run;
        const auto result = AudioConverter(convert).toMp3(downloaded, mp3, stopRequested);
        if (result != AudioConverter::Result::Converted) {
            cleanUp();
            if (result == AudioConverter::Result::Cancelled)
                finishJob(jobId, recordId, State::Cancelled, SongDownload::Problem::None, {}, -1);
            else if (result == AudioConverter::Result::Unavailable)
                finishJob(jobId, recordId, State::Failed, SongDownload::Problem::Tools, {}, -1);
            else  // FFmpeg no encontró un audio que sacar
                finishJob(jobId, recordId, State::Failed, SongDownload::Problem::NoAudio, "convert", -1);
            return;
        }
    }

    // Etiquetas (título, autor y el enlace de origen) y a los audios temporales.
    setState(jobId, State::Importing, 1.0);
    TagWriter::Tags tags;
    tags.title = name;
    tags.artist = author;
    tags.source = url;
    TagWriter::writeMp3(mp3, tags);
    const auto imported = library.importTemporaryDownload(mp3, name, author);
    cleanUp();

    switch (imported.result) {
        case MusicLibrary::ImportResult::Added:
            finishJob(jobId, recordId, State::Done, SongDownload::Problem::None, {}, imported.trackId);
            break;
        case MusicLibrary::ImportResult::Duplicate:
            finishJob(jobId, recordId, State::Duplicate, SongDownload::Problem::None, {}, imported.trackId);
            break;
        case MusicLibrary::ImportResult::Failed:
        case MusicLibrary::ImportResult::NeedsFfmpeg:  // un MP3: no pasa
            finishJob(jobId, recordId, State::Failed, SongDownload::Problem::Other, "import", -1);
            break;
    }
}
