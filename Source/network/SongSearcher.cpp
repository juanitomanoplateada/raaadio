#include "SongSearcher.h"
#include "OnlineMetadata.h"
#include "SongDownload.h"
#include "LinkDownload.h"

SongSearcher::SongSearcher(HttpTransport::Transport t, const juce::String& lang)
    : juce::Thread("Song Searcher"), transport(t ? std::move(t) : HttpTransport::Transport(&HttpTransport::send)),
      language(lang.isNotEmpty() ? lang : juce::String("es"))
{
    startThread(juce::Thread::Priority::low);
}

SongSearcher::~SongSearcher() {
    signalThreadShouldExit();
    notify();
    stopThread(20000);  // un pedido en curso termina por su tiempo de espera
}

void SongSearcher::search(const juce::String& query) {
    {
        const juce::ScopedLock sl(lock);
        pendingQuery = query.trim();
        results.working = true;
    }
    notify();
    sendChangeMessage();
}

SongSearcher::Results SongSearcher::getResults() const {
    const juce::ScopedLock sl(lock);
    return results;
}

void SongSearcher::resolve(const SongSearch::Track& track) {
    {
        const juce::ScopedLock sl(lock);
        const auto it = links.find(track.id);
        if (it != links.end() && it->second.state != Links::State::Error) return;
        Links pending;
        pending.track = track;
        links[track.id] = pending;
        pendingTrack = track;  // la última elegida: las anteriores que esperaban ya no importan
    }
    notify();
    sendChangeMessage();
}

bool SongSearcher::getLinks(juce::int64 trackId, Links& out) const {
    const juce::ScopedLock sl(lock);
    const auto it = links.find(trackId);
    if (it == links.end()) return false;
    out = it->second;
    return true;
}

//==============================================================================
// Álbumes y carátulas

void SongSearcher::searchAlbums(const juce::String& query) {
    {
        const juce::ScopedLock sl(lock);
        pendingAlbumQuery = query.trim();
        albumResults.working = true;
    }
    notify();
    sendChangeMessage();
}

SongSearcher::AlbumResults SongSearcher::getAlbumResults() const {
    const juce::ScopedLock sl(lock);
    return albumResults;
}

void SongSearcher::requestCover(const juce::String& url) {
    if (url.isEmpty()) return;
    {
        const juce::ScopedLock sl(lock);
        if (covers.count(url) > 0 || std::find(pendingCovers.begin(), pendingCovers.end(), url) != pendingCovers.end()) return;
        pendingCovers.push_front(url);  // la última pedida es la que se mira
    }
    notify();
}

juce::Image SongSearcher::getCover(const juce::String& url) const {
    const juce::ScopedLock sl(lock);
    const auto it = covers.find(url);
    return it != covers.end() ? it->second : juce::Image();
}

//==============================================================================
// Listas

void SongSearcher::setListReader(ListReader reader) {
    const juce::ScopedLock sl(lock);
    listReader = std::move(reader);
}

void SongSearcher::openAlbum(const SongLists::Album& album, std::vector<Database::KeyRow> library) {
    {
        const juce::ScopedLock sl(lock);
        OpenRequest request;
        request.generation = list.generation + 1;
        request.album = album;
        list = {};
        list.generation = request.generation;
        list.state = List::State::Loading;
        list.source = List::Source::DeezerAlbum;
        list.title = album.title;
        list.owner = album.artist;
        list.coverUrl = album.coverUrl;
        list.link = album.link;
        list.total = album.tracks;
        listLibrary = std::move(library);
        listMatchingStopped = false;
        pendingOpen = request;
    }
    notify();
    sendChangeMessage();
}

void SongSearcher::openLink(const SongLists::Link& link, std::vector<Database::KeyRow> library) {
    {
        const juce::ScopedLock sl(lock);
        OpenRequest request;
        request.generation = list.generation + 1;
        request.link = link;
        list = {};
        list.generation = request.generation;
        list.state = List::State::Loading;
        list.source = link.kind == SongLists::Link::Kind::DeezerPlaylist ? List::Source::DeezerPlaylist
                    : link.kind == SongLists::Link::Kind::YouTubeList ? List::Source::YouTube : List::Source::DeezerAlbum;
        list.link = link.url;
        listLibrary = std::move(library);
        listMatchingStopped = false;
        pendingOpen = request;
    }
    notify();
    sendChangeMessage();
}

void SongSearcher::closeList() {
    {
        const juce::ScopedLock sl(lock);
        const int generation = list.generation + 1;
        list = {};
        list.generation = generation;
        pendingOpen.reset();
    }
    sendChangeMessage();
}

SongSearcher::List SongSearcher::getList() const {
    const juce::ScopedLock sl(lock);
    return list;
}

bool SongSearcher::isStale(int generation) const {
    const juce::ScopedLock sl(lock);
    return list.generation != generation || threadShouldExit();
}

void SongSearcher::updateList(int generation, const std::function<void(List&)>& change) {
    {
        const juce::ScopedLock sl(lock);
        if (list.generation != generation) return;
        change(list);
        ++list.revision;
    }
    sendChangeMessage();
}

//==============================================================================

void SongSearcher::run() {
    while (!threadShouldExit()) {
        std::optional<juce::String> query, albumQuery, cover;
        std::optional<SongSearch::Track> track;
        std::optional<OpenRequest> open;
        {
            const juce::ScopedLock sl(lock);
            // Primero la búsqueda: lo que se ve en la lista importa más que el detalle; la
            // canción que se mira, más que las de un álbum.
            if (pendingQuery.has_value()) std::swap(query, pendingQuery);
            else if (pendingAlbumQuery.has_value()) std::swap(albumQuery, pendingAlbumQuery);
            else if (pendingTrack.has_value()) std::swap(track, pendingTrack);
            else if (pendingOpen.has_value()) std::swap(open, pendingOpen);
            else if (!pendingCovers.empty()) { cover = pendingCovers.front(); pendingCovers.pop_front(); }
        }
        if (query.has_value()) runSearch(*query);
        else if (albumQuery.has_value()) runAlbumSearch(*albumQuery);
        else if (track.has_value()) runResolve(*track);
        else if (open.has_value()) runOpen(*open);
        else if (cover.has_value()) runCover(*cover);
        else {
            int generation = 0;
            size_t index = 0;
            if (nextToMatch(generation, index)) runMatch(generation, index);
            else wait(-1);
        }
    }
}

HttpTransport::Response SongSearcher::send(HttpTransport::Request request) {
    request.headers = "User-Agent: " + OnlineMetadata::userAgent() + (request.headers.isNotEmpty() ? "\r\n" + request.headers : juce::String());
    return transport(request);
}

void SongSearcher::waitSince(juce::uint32 last, int intervalMs) {
    // notify() despierta antes: se vuelve a esperar lo que falta.
    while (last != 0 && !threadShouldExit()) {
        const auto elapsed = (int) (juce::Time::getMillisecondCounter() - last);
        if (elapsed >= intervalMs) break;
        wait(intervalMs - elapsed);
    }
}

HttpTransport::Response SongSearcher::sendDeezer(const juce::String& url) {
    waitSince(lastDeezer, deezerInterval.load());
    auto response = send({ url, {}, "Accept: application/json" });
    lastDeezer = juce::Time::getMillisecondCounter();
    // "Quota limit exceeded": Deezer cuenta los pedidos de cada 5 s. Se espera y se repite una vez.
    if (response.status == 200 && response.body.contains("Quota limit exceeded") && !threadShouldExit()) {
        waitSince(lastDeezer, 5000);
        response = send({ url, {}, "Accept: application/json" });
        lastDeezer = juce::Time::getMillisecondCounter();
    }
    return response;
}

juce::String SongSearcher::describe(const HttpTransport::Response& response) {
    return response.status == 0 ? juce::String("offline") : "http " + juce::String(response.status);
}

void SongSearcher::runSearch(const juce::String& query) {
    Results found;
    found.query = query;
    if (query.isNotEmpty()) {
        const auto response = send({ SongSearch::deezerSearchUrl(query), {}, "Accept: application/json" });
        if (response.status != 200) {
            found.error = describe(response);
        } else {
            juce::String error;
            found.tracks = SongSearch::parseDeezerSearch(response.body, error);
            found.error = error;
        }
    }

    {
        const juce::ScopedLock sl(lock);
        found.generation = results.generation + 1;
        found.working = pendingQuery.has_value();  // ya hay otra en espera
        results = std::move(found);
    }
    sendChangeMessage();
}

void SongSearcher::runAlbumSearch(const juce::String& query) {
    AlbumResults found;
    found.query = query;
    if (query.isNotEmpty()) {
        const auto response = send({ SongLists::deezerAlbumSearchUrl(query), {}, "Accept: application/json" });
        if (response.status != 200) {
            found.error = describe(response);
        } else {
            juce::String error;
            found.albums = SongLists::parseDeezerAlbumSearch(response.body, error);
            found.error = error;
        }
    }

    {
        const juce::ScopedLock sl(lock);
        found.generation = albumResults.generation + 1;
        found.working = pendingAlbumQuery.has_value();
        albumResults = std::move(found);
    }
    sendChangeMessage();
}

void SongSearcher::runCover(const juce::String& url) {
    HttpTransport::Request request { url, {}, {} };
    request.binary = true;
    const auto response = send(request);
    juce::Image image;
    if (response.status == 200 && response.data.getSize() > 0)
        image = juce::ImageFileFormat::loadFrom(response.data.getData(), response.data.getSize());
    {
        const juce::ScopedLock sl(lock);
        covers[url] = image;  // aunque no haya llegado: no se vuelve a pedir
    }
    sendChangeMessage();
}

bool SongSearcher::askYouTube(const HttpTransport::Request& request, bool music, std::vector<SongSearch::Video>& videos,
                              juce::String& error, int intervalMs) {
    if (youTubeBlockedUntil != 0 && juce::Time::getMillisecondCounter() < youTubeBlockedUntil) {
        error = "youtube_wait";
        return false;
    }

    waitSince(lastYouTube, intervalMs);  // pausa desde el pedido anterior
    if (threadShouldExit()) return false;

    const auto response = send(request);
    lastYouTube = juce::Time::getMillisecondCounter();
    if (response.status == 429) {
        youTubeBlockedUntil = lastYouTube + 15 * 60 * 1000;
        error = "youtube_wait";
        return false;
    }
    if (response.status != 200) {
        error = describe(response);
        return false;
    }
    auto found = music ? SongSearch::parseYouTubeMusicSearch(response.body) : SongSearch::parseYouTubeSearch(response.body);
    videos.insert(videos.end(), found.begin(), found.end());
    return true;
}

void SongSearcher::runResolve(SongSearch::Track track) {
    Links result;

    // 1. Deezer: año e invitados (si no responde, alcanza con lo de la búsqueda).
    const auto detail = send({ SongSearch::deezerTrackUrl(track.id), {}, "Accept: application/json" });
    if (detail.status == 200) SongSearch::parseDeezerTrack(detail.body, track);

    // 2. La carátula.
    if (track.coverUrl.isNotEmpty() && !threadShouldExit()) {
        HttpTransport::Request coverRequest { track.coverUrl, {}, {} };
        coverRequest.binary = true;
        const auto cover = send(coverRequest);
        if (cover.status == 200 && cover.data.getSize() > 0)
            result.cover = juce::ImageFileFormat::loadFrom(cover.data.getData(), cover.data.getSize());
    }

    // 3. YouTube Music (el audio oficial de las disqueras); si allá no coincide, YouTube.
    juce::String error;
    const int interval = youTubeInterval.load();
    auto videos = SongSearch::findVideos(track, language, [this, interval](const HttpTransport::Request& r, bool music,
                                                                           std::vector<SongSearch::Video>& found, juce::String& e) {
        return askYouTube(r, music, found, e, interval);
    }, error, maxVideos);

    result.track = track;
    result.videos = std::move(videos);
    result.error = error;
    result.state = result.videos.empty() && error.isNotEmpty() ? Links::State::Error : Links::State::Done;
    {
        const juce::ScopedLock sl(lock);
        links[track.id] = result;
    }
    sendChangeMessage();
}

//==============================================================================
// Abrir una lista

void SongSearcher::runOpen(const OpenRequest& request) {
    if (isStale(request.generation)) return;
    if (request.link.kind == SongLists::Link::Kind::YouTubeList) runOpenYouTube(request);
    else runOpenDeezer(request);
}

void SongSearcher::runOpenDeezer(const OpenRequest& request) {
    const int generation = request.generation;
    const bool playlist = request.link.kind == SongLists::Link::Kind::DeezerPlaylist;
    const juce::int64 id = request.link.kind == SongLists::Link::Kind::None ? request.album.id : request.link.id.getLargeIntValue();
    auto fail = [this, generation](const juce::String& error) {
        updateList(generation, [&error](List& l) { l.state = List::State::Error; l.error = error; });
    };

    // 1. La cabecera: título, de quién es, carátula, año.
    SongLists::Album album = request.album;
    SongLists::Playlist header;
    {
        const auto response = sendDeezer(playlist ? SongLists::deezerPlaylistUrl(id) : SongLists::deezerAlbumUrl(id));
        if (isStale(generation)) return;
        juce::String error;
        const bool ok = response.status == 200
                     && (playlist ? SongLists::parseDeezerPlaylist(response.body, header, error)
                                  : SongLists::parseDeezerAlbum(response.body, album, error));
        // Un álbum de la búsqueda ya trae lo necesario; uno pegado, no.
        if (!ok && (playlist || album.title.isEmpty()))
            return fail(response.status != 200 ? describe(response) : error.isNotEmpty() ? error : juce::String("invalid response"));
        updateList(generation, [&](List& l) {
            if (playlist) {
                l.title = header.title;
                l.owner = header.owner;
                l.coverUrl = header.coverUrl;
                l.link = header.link.isNotEmpty() ? header.link : l.link;
                l.total = header.tracks;
            } else {
                l.title = album.title;
                l.owner = album.artist;
                l.coverUrl = album.coverUrl;
                l.link = album.link.isNotEmpty() ? album.link : l.link;
                l.year = album.year;
                l.total = juce::jmax(l.total, album.tracks);
            }
        });
        requestCover(playlist ? header.coverUrl : album.coverUrl);
    }

    // 2. Las canciones, de a páginas.
    std::vector<SongSearch::Track> tracks;
    for (int index = 0; (int) tracks.size() < SongLists::maxSongs;) {
        const auto response = sendDeezer(playlist ? SongLists::deezerPlaylistTracksUrl(id, index)
                                                  : SongLists::deezerAlbumTracksUrl(id, index));
        if (isStale(generation)) return;
        if (response.status != 200) return fail(describe(response));
        juce::String error;
        bool more = false;
        auto page = SongLists::parseDeezerTracks(response.body, error, more);
        if (error.isNotEmpty()) return fail(error);
        index += (int) page.size();
        for (auto& t : page)
            if ((int) tracks.size() < SongLists::maxSongs) tracks.push_back(std::move(t));
        if (!more || page.empty()) break;
    }
    if (tracks.empty()) return fail("empty");

    // Lo que la página de un álbum no repite en cada canción.
    std::vector<ListItem> items;
    for (size_t i = 0; i < tracks.size(); ++i) {
        ListItem item;
        item.track = tracks[i];
        if (!playlist) {
            if (item.track.album.isEmpty()) item.track.album = album.title;
            if (item.track.coverUrl.isEmpty()) item.track.coverUrl = album.coverUrl;
            if (item.track.year == 0) item.track.year = album.year;
        }
        if (item.track.position <= 0 || playlist) item.track.position = (int) i + 1;
        item.ownedId = SongSearch::findInLibrary(item.track, listLibrary);
        if (item.ownedId >= 0) item.state = ListItem::State::Skipped;
        items.push_back(std::move(item));
    }
    updateList(generation, [&](List& l) {
        l.items = std::move(items);
        l.total = juce::jmax(l.total, (int) l.items.size());
        l.checked = 0;
        for (const auto& item : l.items) l.checked += item.state == ListItem::State::Skipped ? 1 : 0;
        l.state = l.checked == (int) l.items.size() ? List::State::Done : List::State::Matching;
    });
}

void SongSearcher::runOpenYouTube(const OpenRequest& request) {
    const int generation = request.generation;
    auto fail = [this, generation](const juce::String& error) {
        updateList(generation, [&error](List& l) { l.state = List::State::Error; l.error = error; });
    };
    ListReader reader;
    {
        const juce::ScopedLock sl(lock);
        reader = listReader;
    }
    if (!reader) return fail("tools");

    // yt-dlp imprime una línea por video, sin bajar nada.
    std::vector<SongLists::Entry> entries;
    juce::String title;
    int count = 0;
    juce::StringArray output;
    const int code = reader(request.link.url, [&](const juce::String& line) {
        SongLists::Entry entry;
        if (SongLists::parseListLine(line, entry, title, count)) {
            if ((int) entries.size() < SongLists::maxSongs) entries.push_back(entry);
            return;
        }
        output.add(line);
        if (output.size() > 40) output.remove(0);
    }, [this, generation] { return isStale(generation); });
    if (isStale(generation)) return;

    if (entries.empty()) {
        if (code == ProcessRunner::couldNotStart) return fail("tools");
        if (code == SongLists::youTubePaused) return fail("youtube_wait");
        const auto text = output.joinIntoString("\n");
        using P = SongDownload::Problem;
        const auto problem = LinkDownload::classify(text);
        if (problem == P::RateLimited || problem == P::BotCheck) return fail("youtube_wait");
        if (problem == P::LoginRequired) return fail("private");
        if (problem == P::Network || code == ProcessRunner::timedOut) return fail("offline");
        if (code == 0 || problem == P::Unavailable || text.containsIgnoreCase("does not exist")) return fail(code == 0 ? "empty" : "unavailable");
        auto last = output.isEmpty() ? juce::String() : output[output.size() - 1];
        for (int i = output.size(); --i >= 0;)
            if (output[i].startsWith("ERROR:")) { last = output[i].fromFirstOccurrenceOf("ERROR:", false, false).trim(); break; }
        return fail(last.isNotEmpty() ? last.substring(0, 160) : juce::String("error"));
    }

    // Con los datos del video mientras Deezer no diga otra cosa.
    std::vector<ListItem> items;
    for (size_t i = 0; i < entries.size(); ++i) {
        ListItem item;
        item.video = entries[i].video;
        item.available = entries[i].available;
        item.track = SongLists::trackFromVideo(item.video);
        item.track.position = entries[i].index > 0 ? entries[i].index : (int) i + 1;
        item.fromDeezer = false;
        item.ownedId = SongSearch::findInLibrary(item.track, listLibrary);
        if (!item.available) item.state = ListItem::State::Skipped;
        items.push_back(std::move(item));
    }
    juce::String coverUrl;
    for (const auto& item : items)
        if (item.available) { coverUrl = "https://i.ytimg.com/vi/" + item.video.id + "/mqdefault.jpg"; break; }
    updateList(generation, [&](List& l) {
        l.title = title.isNotEmpty() ? title : request.link.id;
        l.owner = "YouTube";
        l.coverUrl = coverUrl;
        l.items = std::move(items);
        l.total = juce::jmax(count, (int) l.items.size());
        l.checked = 0;
        for (const auto& item : l.items) l.checked += item.state == ListItem::State::Skipped ? 1 : 0;
        l.state = l.checked == (int) l.items.size() ? List::State::Done : List::State::Matching;
    });
    requestCover(coverUrl);
}

bool SongSearcher::nextToMatch(int& generation, size_t& index) {
    const juce::ScopedLock sl(lock);
    if (list.state != List::State::Matching || listMatchingStopped) return false;
    for (size_t i = 0; i < list.items.size(); ++i) {
        if (list.items[i].state == ListItem::State::Pending) {
            generation = list.generation;
            index = i;
            return true;
        }
    }
    return false;
}

void SongSearcher::runMatch(int generation, size_t index) {
    ListItem item;
    List::Source source;
    {
        const juce::ScopedLock sl(lock);
        if (list.generation != generation || index >= list.items.size()) return;
        item = list.items[index];
        source = list.source;
    }

    auto finish = [this, generation, index](const ListItem& done, bool stopMatching, const juce::String& listError) {
        updateList(generation, [&](List& l) {
            if (index < l.items.size()) l.items[index] = done;
            l.checked = 0;
            for (const auto& i : l.items) l.checked += i.state != ListItem::State::Pending ? 1 : 0;
            if (stopMatching) {
                listMatchingStopped = true;
                l.error = listError;
            }
            if (l.checked == (int) l.items.size()) l.state = List::State::Done;
        });
    };

    if (source == List::Source::YouTube) {
        // El video ya está: se buscan sus datos en Deezer (el artista y el título bien escritos,
        // el álbum y el ISRC). Si Deezer no la tiene, quedan los del título del video.
        const auto response = sendDeezer(SongSearch::deezerSearchUrl(SongLists::deezerQuery(item.video), 8));
        if (isStale(generation)) return;
        if (response.status == 200) {
            juce::String error;
            const auto candidates = SongSearch::parseDeezerSearch(response.body, error);
            double score = 0.0;
            const int best = SongLists::bestDeezerMatch(candidates, item.video, score);
            if (best >= 0) {
                const int position = item.track.position;
                item.track = candidates[(size_t) best];
                item.track.position = position;
                item.fromDeezer = true;
                item.video.score = score;
                item.ownedId = SongSearch::findInLibrary(item.track, listLibrary);
            }
        } else {
            item.error = describe(response);
        }
        item.state = ListItem::State::Done;
        finish(item, false, {});
        return;
    }

    // Un álbum o una playlist de Deezer: lo mismo que con una canción suelta, más espaciado.
    // Si el operador ya la miró, ya está.
    {
        Links known;
        if (getLinks(item.track.id, known) && known.state != Links::State::Pending) {
            const int position = item.track.position;  // en la lista (el detalle trae la del álbum)
            item.track = known.track;
            item.track.position = position;
            item.state = known.state == Links::State::Error ? ListItem::State::Error : ListItem::State::Done;
            item.error = known.error;
            finish(item, false, {});
            return;
        }
    }
    auto track = item.track;
    const int position = track.position;
    const auto detail = sendDeezer(SongSearch::deezerTrackUrl(track.id));
    if (isStale(generation)) return;
    if (detail.status == 200) SongSearch::parseDeezerTrack(detail.body, track);

    juce::String error;
    const int interval = listYouTubeInterval.load();
    auto videos = SongSearch::findVideos(track, language, [this, interval](const HttpTransport::Request& r, bool music,
                                                                           std::vector<SongSearch::Video>& found, juce::String& e) {
        return askYouTube(r, music, found, e, interval);
    }, error, maxVideos);
    if (threadShouldExit()) return;

    if (error == "youtube_wait" && videos.empty()) {
        // YouTube pidió esperar: el resto no se busca ahora (lo que se descargue se busca a su turno).
        finish(item, true, "youtube_wait");
        return;
    }
    Links result;
    result.track = track;
    result.videos = std::move(videos);
    result.error = error;
    result.state = result.videos.empty() && error.isNotEmpty() ? Links::State::Error : Links::State::Done;
    {
        const juce::ScopedLock sl(lock);
        const auto it = links.find(track.id);
        if (it == links.end() || it->second.state != Links::State::Done) links[track.id] = result;
    }
    item.track = track;
    item.track.position = position;
    item.error = error;
    item.state = result.state == Links::State::Error ? ListItem::State::Error : ListItem::State::Done;
    finish(item, false, {});
}
