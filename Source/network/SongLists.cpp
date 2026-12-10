#include "SongLists.h"
#include "SongDownload.h"
#include "LinkDownload.h"

namespace SongLists {

namespace {
    juce::String escape(const juce::String& text) { return juce::URL::addEscapeChars(text.trim(), true); }

    // El dominio, en minúsculas y sin "www." ni "m.".
    juce::String hostOf(const juce::String& url) {
        auto host = url.fromFirstOccurrenceOf("://", false, false);
        for (auto stop : { "/", "?", "#" }) host = host.upToFirstOccurrenceOf(stop, false, false);
        host = host.fromLastOccurrenceOf("@", false, false).upToFirstOccurrenceOf(":", false, false).toLowerCase();
        for (const juce::String prefix : { "www.", "m." })
            if (host.startsWith(prefix)) host = host.substring(prefix.length());
        return host;
    }

    bool hostIs(const juce::String& host, const juce::String& domain) {
        return host == domain || host.endsWith("." + domain);
    }

    // La ruta sin el dominio ni la consulta: "/es/album/302127".
    juce::String pathOf(const juce::String& url) {
        auto rest = url.fromFirstOccurrenceOf("://", false, false);
        rest = rest.fromFirstOccurrenceOf("/", true, false);
        return rest.upToFirstOccurrenceOf("?", false, false).upToFirstOccurrenceOf("#", false, false);
    }

    // El valor de un parámetro de la consulta ("list" de "...?v=x&list=PL...").
    juce::String queryParam(const juce::String& url, const juce::String& name) {
        const auto query = url.fromFirstOccurrenceOf("?", false, false).upToFirstOccurrenceOf("#", false, false);
        for (const auto& pair : juce::StringArray::fromTokens(query, "&", ""))
            if (pair.upToFirstOccurrenceOf("=", false, false) == name)
                return juce::URL::removeEscapeChars(pair.fromFirstOccurrenceOf("=", false, false));
        return {};
    }

    bool isListId(const juce::String& id) {
        return id.length() >= 2 && id.length() <= 80
            && id.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
    }

    // El número que sigue a "album" o "playlist" en la ruta de Deezer ("/es/album/302127").
    juce::String deezerId(const juce::String& path, const juce::String& kind) {
        const auto parts = juce::StringArray::fromTokens(path, "/", "");
        for (int i = 0; i + 1 < parts.size(); ++i)
            if (parts[i] == kind && parts[i + 1].isNotEmpty() && parts[i + 1].containsOnly("0123456789"))
                return parts[i + 1];
        return {};
    }

    juce::String errorOf(const juce::var& root) {
        if (!root.isObject()) return "invalid response";
        if (!root["error"].isObject()) return {};
        const auto message = root["error"]["message"].toString();
        return message.isNotEmpty() ? message : juce::String("error");
    }

    int yearOf(const juce::String& date) {
        const int year = date.length() >= 4 ? date.substring(0, 4).getIntValue() : 0;
        return year > 1900 ? year : 0;
    }

    // Un texto JSON ("%(campo)j" de yt-dlp) o "NA" si yt-dlp no lo sabe.
    juce::String decodePrinted(const juce::String& text) {
        auto value = text.trim();
        if (value.startsWithChar('"')) {
            const auto parsed = juce::JSON::fromString(value);
            if (parsed.isString()) value = parsed.toString();
        }
        return value == "NA" || value == "null" ? juce::String() : value.trim();
    }

    // El título sin lo que va entre paréntesis o corchetes.
    juce::String withoutBrackets(const juce::String& text) {
        juce::String result;
        int depth = 0;
        for (auto p = text.getCharPointer(); !p.isEmpty(); ++p) {
            const auto c = *p;
            if (c == '(' || c == '[') ++depth;
            else if ((c == ')' || c == ']') && depth > 0) --depth;
            else if (depth == 0) result << juce::String::charToString(c);
        }
        result = result.trim();
        while (result.contains("  ")) result = result.replace("  ", " ");
        return result.isNotEmpty() ? result : text.trim();
    }

    bool containsWord(const juce::String& lowerText, const juce::String& word) {
        const auto padded = " " + lowerText.replaceCharacters("()[]-_.,:/|", "           ") + " ";
        return padded.contains(" " + word + " ");
    }

    // Lo que dice un paréntesis del título que no es parte de la canción: "(Video Oficial)",
    // "[HD]", "(Lyric Video)". Lo que cambia la grabación ("(En Vivo)", "(Remix)") se queda.
    bool isNoise(const juce::String& bracket) {
        const auto text = bracket.toLowerCase();
        for (auto version : { "vivo", "live", "remix", "acustico", "acoustic", "unplugged", "version", "en directo" })
            if (containsWord(text, version)) return false;
        for (auto noise : { "official", "oficial", "video", "videoclip", "clip", "audio", "lyric", "lyrics", "letra",
                            "hd", "4k", "hq", "visualizer", "visualizador", "mv", "music" })
            if (containsWord(text, noise)) return true;
        return false;
    }

    juce::String cleanTitle(const juce::String& title) {
        // "Título | Video Oficial": lo de después de la barra sobra.
        auto text = title.upToFirstOccurrenceOf(" | ", false, false).trim();
        juce::String result;
        int start = -1, depth = 0;
        for (int i = 0; i < text.length(); ++i) {
            const auto c = text[i];
            if (c == '(' || c == '[') {
                if (depth++ == 0) start = i;
            } else if ((c == ')' || c == ']') && depth > 0) {
                if (--depth == 0) {
                    const auto bracket = text.substring(start, i + 1);
                    if (!isNoise(bracket)) result << bracket;
                    start = -1;
                }
            } else if (depth == 0) {
                result << juce::String::charToString(c);
            }
        }
        result = result.trim();
        while (result.contains("  ")) result = result.replace("  ", " ");
        for (auto quote : { "\"", "'" })
            if (result.length() > 2 && result.startsWith(quote) && result.endsWith(quote))
                result = result.substring(1, result.length() - 1).trim();
        return result.isNotEmpty() ? result : title.trim();
    }

    juce::String cleanArtist(const juce::String& artist) {
        auto text = artist.trim();
        for (auto suffix : { " Official Channel", " Canal Oficial", " - Topic", " - Tema", "VEVO", " Oficial", " Official" })
            if (text.endsWithIgnoreCase(suffix) && text.length() > (int) strlen(suffix))
                text = text.dropLastCharacters((int) strlen(suffix)).trim();
        return text;
    }
}

//==============================================================================
// Enlaces

Link parseLink(const juce::String& text) {
    Link link;
    const auto trimmed = text.trim();
    const auto url = LinkDownload::normalise(trimmed);
    if (url.isEmpty()) return link;

    const auto host = hostOf(url);
    const bool deezer = hostIs(host, "deezer.com");
    const bool deezerShort = hostIs(host, "deezer.page.link") || hostIs(host, "link.deezer.com") || hostIs(host, "dzr.page.link");
    const bool youtube = hostIs(host, "youtube.com") || hostIs(host, "youtu.be");
    const bool spotify = hostIs(host, "spotify.com") || hostIs(host, "spotify.link");
    // "Mr.Kitty" o "Dr. Dre" no son enlaces: si no empieza como uno, solo cuentan los de los servicios.
    const auto lower = trimmed.toLowerCase();
    const bool explicitUrl = lower.startsWith("http://") || lower.startsWith("https://") || lower.startsWith("www.");
    if (!explicitUrl && !deezer && !deezerShort && !youtube && !spotify) return link;

    link.url = url;
    if (deezer) {
        const auto path = pathOf(url);
        if (const auto id = deezerId(path, "album"); id.isNotEmpty()) { link.kind = Link::Kind::DeezerAlbum; link.id = id; }
        else if (const auto pl = deezerId(path, "playlist"); pl.isNotEmpty()) { link.kind = Link::Kind::DeezerPlaylist; link.id = pl; }
        else link.kind = Link::Kind::Other;
        return link;
    }
    if (deezerShort) { link.kind = Link::Kind::DeezerShort; return link; }
    if (spotify) { link.kind = Link::Kind::Spotify; return link; }
    if (youtube) {
        const auto list = queryParam(url, "list");
        // WL, LL y LM son las listas personales (ver más tarde, me gusta): piden la sesión.
        if (isListId(list) && list != "WL" && list != "LL" && list != "LM") {
            link.kind = Link::Kind::YouTubeList;
            link.id = list;
            const auto video = queryParam(url, "v");
            // Un mix (RD...) solo existe junto a su video; las demás, como lista.
            link.url = list.startsWith("RD") && SongDownload::isValidVideoId(video)
                     ? "https://www.youtube.com/watch?v=" + video + "&list=" + list
                     : "https://www.youtube.com/playlist?list=" + list;
            return link;
        }
        // Un álbum de YouTube Music por su página: music.youtube.com/browse/MPREb_...
        const auto parts = juce::StringArray::fromTokens(pathOf(url), "/", "");
        const int browse = parts.indexOf("browse");
        if (host.startsWith("music.") && browse >= 0 && browse + 1 < parts.size() && parts[browse + 1].startsWith("MPRE")
            && isListId(parts[browse + 1])) {
            link.kind = Link::Kind::YouTubeList;
            link.id = parts[browse + 1];
            link.url = "https://music.youtube.com/browse/" + link.id;
            return link;
        }
    }
    link.kind = Link::Kind::Other;
    return link;
}

//==============================================================================
// Deezer

juce::String deezerAlbumSearchUrl(const juce::String& query, int limit) {
    return "https://api.deezer.com/search/album?q=" + escape(query) + "&limit=" + juce::String(limit);
}

std::vector<Album> parseDeezerAlbumSearch(const juce::String& json, juce::String& error) {
    std::vector<Album> albums;
    const auto root = juce::JSON::parse(json);
    error = errorOf(root);
    if (error.isNotEmpty()) return albums;
    if (const auto* data = root["data"].getArray()) {
        for (const auto& item : *data) {
            if (item["type"].toString().isNotEmpty() && item["type"].toString() != "album") continue;
            Album a;
            a.id = (juce::int64) item["id"];
            a.title = item["title"].toString().trim();
            a.artist = item["artist"]["name"].toString().trim();
            a.coverUrl = item["cover_medium"].toString();
            a.link = item["link"].toString();
            a.recordType = item["record_type"].toString();
            a.tracks = (int) item["nb_tracks"];
            a.explicitLyrics = (bool) item["explicit_lyrics"];
            if (a.id != 0 && a.title.isNotEmpty()) albums.push_back(std::move(a));
        }
    }
    return albums;
}

juce::String deezerAlbumUrl(juce::int64 id) { return "https://api.deezer.com/album/" + juce::String(id); }

bool parseDeezerAlbum(const juce::String& json, Album& album, juce::String& error) {
    const auto root = juce::JSON::parse(json);
    error = errorOf(root);
    if (error.isNotEmpty()) return false;
    if (root["title"].toString().isEmpty()) {
        error = "invalid response";
        return false;
    }
    album.id = (juce::int64) root["id"];
    album.title = root["title"].toString().trim();
    if (const auto artist = root["artist"]["name"].toString().trim(); artist.isNotEmpty()) album.artist = artist;
    if (const auto cover = root["cover_medium"].toString(); cover.isNotEmpty()) album.coverUrl = cover;
    if (const auto link = root["link"].toString(); link.isNotEmpty()) album.link = link;
    if (const auto type = root["record_type"].toString(); type.isNotEmpty()) album.recordType = type;
    if ((int) root["nb_tracks"] > 0) album.tracks = (int) root["nb_tracks"];
    album.year = yearOf(root["release_date"].toString());
    return true;
}

juce::String deezerAlbumTracksUrl(juce::int64 id, int index) {
    return "https://api.deezer.com/album/" + juce::String(id) + "/tracks?limit=100&index=" + juce::String(index);
}

juce::String deezerPlaylistUrl(juce::int64 id) { return "https://api.deezer.com/playlist/" + juce::String(id); }

bool parseDeezerPlaylist(const juce::String& json, Playlist& playlist, juce::String& error) {
    const auto root = juce::JSON::parse(json);
    error = errorOf(root);
    if (error.isNotEmpty()) return false;
    if (root["title"].toString().isEmpty()) {
        error = "invalid response";
        return false;
    }
    playlist.id = (juce::int64) root["id"];
    playlist.title = root["title"].toString().trim();
    playlist.owner = root["creator"]["name"].toString().trim();
    if (playlist.owner.isEmpty()) playlist.owner = root["user"]["name"].toString().trim();
    playlist.coverUrl = root["picture_medium"].toString();
    playlist.link = root["link"].toString();
    playlist.tracks = (int) root["nb_tracks"];
    return true;
}

juce::String deezerPlaylistTracksUrl(juce::int64 id, int index) {
    return "https://api.deezer.com/playlist/" + juce::String(id) + "/tracks?limit=100&index=" + juce::String(index);
}

std::vector<SongSearch::Track> parseDeezerTracks(const juce::String& json, juce::String& error, bool& more) {
    std::vector<SongSearch::Track> tracks;
    more = false;
    const auto root = juce::JSON::parse(json);
    error = errorOf(root);
    if (error.isNotEmpty()) return tracks;
    if (const auto* data = root["data"].getArray()) {
        for (const auto& item : *data) {
            SongSearch::Track t;
            if (SongSearch::readDeezerTrack(item, t)) tracks.push_back(std::move(t));
        }
        more = root["next"].toString().isNotEmpty() && !data->isEmpty();
    }
    return tracks;
}

//==============================================================================
// YouTube

juce::StringArray listArguments(const DownloadTools::Paths& tools, const juce::String& url) {
    juce::StringArray args { tools.ytDlp.getFullPathName(),
        "--no-config", "--flat-playlist", "--no-cache-dir", "--encoding", "utf-8",
        "--playlist-items", "1:" + juce::String(maxSongs),
        // Como en las descargas: pocos reintentos y una pausa entre pedidos.
        "--retries", "3", "--extractor-retries", "1", "--socket-timeout", "30", "--sleep-requests", "1",
        // Los textos en JSON: un tabulador en un título no corre las columnas.
        "--print", "[raaadio-item] %(id)s\t%(duration)s\t%(title)j\t%(channel,uploader)j\t%(playlist_title)j\t"
                   "%(playlist_count)s\t%(playlist_index)s" };
    if (tools.jsRuntime.existsAsFile()) {
        args.add("--js-runtimes");
        args.add(tools.jsRuntimeName + ":" + tools.jsRuntime.getFullPathName());
    }
    args.add("--");
    args.add(url);
    return args;
}

bool parseListLine(const juce::String& line, Entry& entry, juce::String& listTitle, int& listCount) {
    const auto text = line.trimEnd();
    if (!text.startsWith("[raaadio-item] ")) return false;
    const auto fields = juce::StringArray::fromTokens(text.substring(15), "\t", "");
    if (fields.size() < 7) return false;

    entry = {};
    auto& v = entry.video;
    v.id = fields[0].trim();
    if (v.id.isEmpty() || v.id == "NA") return false;
    v.duration = juce::roundToInt(fields[1].getDoubleValue());
    v.title = decodePrinted(fields[2]);
    v.channel = decodePrinted(fields[3]);
    v.artists = v.channel;
    // Canal "Artista - Topic": el audio que publica la disquera (los álbumes de YouTube Music).
    if (v.channel.endsWith(" - Topic") || v.channel.endsWith(" - Tema")) {
        v.kind = SongSearch::Video::Kind::OfficialAudio;
        v.artists = v.channel.upToLastOccurrenceOf(" - ", false, false);
    }
    v.score = 1.0;  // el video lo eligió quien armó la lista
    entry.index = fields[6].getIntValue();
    const auto lowerTitle = v.title.toLowerCase();
    entry.available = SongDownload::isValidVideoId(v.id) && v.title.isNotEmpty()
                   && !(lowerTitle.startsWith("[") && lowerTitle.endsWith("]")
                        && (lowerTitle.contains("private") || lowerTitle.contains("deleted") || lowerTitle.contains("unavailable")
                            || lowerTitle.contains("privado") || lowerTitle.contains("eliminado") || lowerTitle.contains("no disponible")));

    if (const auto title = decodePrinted(fields[4]); title.isNotEmpty()) listTitle = title;
    if (const int count = fields[5].getIntValue(); count > 0) listCount = count;
    return true;
}

Guess guessFromVideo(const SongSearch::Video& video) {
    Guess g;
    const auto title = video.title.trim();
    const auto channel = video.channel.isNotEmpty() ? video.channel : video.artists;

    // El canal de la disquera ("Artista - Topic"): el título es solo el de la canción.
    if (video.kind == SongSearch::Video::Kind::OfficialAudio || channel.endsWith(" - Topic") || channel.endsWith(" - Tema")) {
        g.artist = cleanArtist(video.artists.isNotEmpty() ? video.artists : channel);
        g.title = cleanTitle(title);
        return g;
    }
    // "Artista - Título (Video Oficial)".
    for (const auto separator : { juce::String(" - "), juce::String::fromUTF8(" \xe2\x80\x93 "), juce::String::fromUTF8(" \xe2\x80\x94 ") }) {
        const int at = title.indexOf(separator);
        if (at > 0) {
            const auto artist = cleanArtist(title.substring(0, at));
            const auto song = cleanTitle(title.substring(at + separator.length()));
            if (artist.isNotEmpty() && song.isNotEmpty()) {
                g.artist = artist;
                g.title = song;
                return g;
            }
        }
    }
    g.artist = cleanArtist(channel);
    g.title = cleanTitle(title);
    return g;
}

SongSearch::Track trackFromVideo(const SongSearch::Video& video) {
    const auto g = guessFromVideo(video);
    SongSearch::Track t;
    // Negativo y estable: no choca con los de Deezer y el mismo video da el mismo.
    const auto hash = (juce::int64) (video.id.hashCode64() & 0x3fffffffffffffffLL);
    t.id = -(hash != 0 ? hash : 1);
    t.artist = g.artist;
    t.title = g.title;
    t.titleShort = withoutBrackets(g.title);
    if (t.titleShort != t.title) t.version = t.title.fromFirstOccurrenceOf(t.titleShort, false, false).trim();
    t.duration = video.duration;
    return t;
}

juce::String deezerQuery(const SongSearch::Video& video) {
    const auto g = guessFromVideo(video);
    return (g.artist + " " + g.title.removeCharacters("()[]")).trim();
}

int bestDeezerMatch(const std::vector<SongSearch::Track>& candidates, const SongSearch::Video& video, double& score) {
    int best = -1;
    score = 0.0;
    for (size_t i = 0; i < candidates.size(); ++i) {
        const double s = SongSearch::matchScore(candidates[i], video);
        if (s > score + 0.001) {
            score = s;
            best = (int) i;
        }
    }
    return score >= SongSearch::goodMatch ? best : -1;
}

//==============================================================================

int estimateSeconds(int songs) {
    if (songs <= 0) return 0;
    // Cada una: la pausa entre descargas, algo de azar y lo que tarda en bajar, convertir e importar.
    constexpr int perSong = SongDownload::secondsBetween + 5 + 50;
    const int fullHours = (songs - 1) / SongDownload::perHour;
    return fullHours * 3600 + (songs - fullHours * SongDownload::perHour) * perSong;
}

}
