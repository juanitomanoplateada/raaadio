#pragma once
#include <JuceHeader.h>
#include <deque>
#include <map>
#include <optional>
#include "SongSearch.h"
#include "SongLists.h"
#include "../helpers/ProcessRunner.h"

// Hace los pedidos de la búsqueda de canciones en su propio hilo (la ventana nunca se
// congela): la búsqueda en Deezer y, para la canción elegida, su detalle, su carátula y sus
// enlaces de YouTube. Cuida a YouTube: un pedido a la vez con una pausa entre ellos, solo para
// la canción que se mira, lo ya encontrado no se vuelve a pedir y, si YouTube pide esperar
// (HTTP 429), no se le pide nada durante 15 minutos.
//
// También abre álbumes y playlists (SongLists): baja la lista de canciones y, de a una y con
// más pausa (listYouTubeIntervalMs), le busca a cada una su video en YouTube (o, en una lista
// de YouTube, sus datos en Deezer). Lo que ya está en la biblioteca no se busca. La canción que
// el operador mira va antes que las de la lista.
class SongSearcher : public juce::ChangeBroadcaster, private juce::Thread {
public:
    // transport: para las pruebas; por omisión, HTTP de verdad. language: "es" o "en".
    explicit SongSearcher(HttpTransport::Transport transport = {}, const juce::String& language = "es");
    ~SongSearcher() override;

    // Busca en Deezer. Una búsqueda nueva reemplaza a la que esperaba su turno.
    void search(const juce::String& query);
    struct Results {
        int generation = 0;      // cambia cada vez que termina una búsqueda
        juce::String query;
        bool working = false;
        std::vector<SongSearch::Track> tracks;
        juce::String error;      // "offline", "http 503" o el mensaje de Deezer
    };
    Results getResults() const;

    // Enlaces de una canción. Lo pedido queda guardado: pedir la misma otra vez no se conecta
    // (salvo que la vez anterior diera error).
    void resolve(const SongSearch::Track& track);
    struct Links {
        enum class State { Pending, Done, Error };
        State state = State::Pending;
        SongSearch::Track track;                // con año e invitados, si Deezer los dio
        std::vector<SongSearch::Video> videos;  // de más a menos parecido
        juce::String error;                     // "offline", "youtube_wait", "http 400"...
        juce::Image cover;
    };
    // false si nunca se pidió.
    bool getLinks(juce::int64 trackId, Links& out) const;

    //==========================================================================
    // Álbumes

    // Busca álbumes en Deezer. Una búsqueda nueva reemplaza a la que esperaba su turno.
    void searchAlbums(const juce::String& query);
    struct AlbumResults {
        int generation = 0;
        juce::String query;
        bool working = false;
        std::vector<SongLists::Album> albums;
        juce::String error;
    };
    AlbumResults getAlbumResults() const;

    // Una carátula (de un álbum o una playlist): se pide una vez. Inválida mientras no llega.
    void requestCover(const juce::String& url);
    juce::Image getCover(const juce::String& url) const;

    //==========================================================================
    // Listas: un álbum o una playlist

    // Lee una lista de YouTube con yt-dlp (SongDownloader::readList): llama a onLine con cada
    // línea y devuelve el código de salida. Sin esto, las listas de YouTube no se pueden abrir.
    using ListReader = std::function<int(const juce::String& url, const ProcessRunner::LineCallback& onLine,
                                         const ProcessRunner::StopCheck& shouldStop)>;
    void setListReader(ListReader reader);

    struct ListItem {
        enum class State { Pending, Done, Error, Skipped };
        SongSearch::Track track;   // los datos de Deezer o, en una lista de YouTube sin ellos, los del video
        SongSearch::Video video;   // lista de YouTube: su video. De Deezer: los videos están en getLinks()
        State state = State::Pending;  // Skipped: ya está en la biblioteca y no se buscó
        bool fromDeezer = true;    // los datos son de Deezer
        bool available = true;     // YouTube: el video no es privado ni fue borrado
        int ownedId = -1;          // la canción de la biblioteca, -1 si no está
        juce::String error;
    };
    struct List {
        enum class Source { DeezerAlbum, DeezerPlaylist, YouTube };
        enum class State { None, Loading, Matching, Done, Error };
        int generation = 0;   // cambia al abrir otra
        int revision = 0;     // cambia con cada novedad
        Source source = Source::DeezerAlbum;
        State state = State::None;
        juce::String title, owner, coverUrl, link;
        int year = 0;
        int total = 0;        // cuántas tiene la lista (si pasa de SongLists::maxSongs, se cortó)
        std::vector<ListItem> items;
        int checked = 0;      // cuántas ya se buscaron (o se saltaron)
        // "offline", "http 404", "tools", "youtube_wait", "empty", "private", "unavailable" o el
        // mensaje del servicio. Con la lista abierta, "youtube_wait" quiere decir que se dejó de
        // buscar el resto (lo que se descargue se busca al llegar su turno).
        juce::String error;
    };
    // library: las claves de la biblioteca (para no buscar lo que ya se tiene).
    void openAlbum(const SongLists::Album& album, std::vector<Database::KeyRow> library);
    void openLink(const SongLists::Link& link, std::vector<Database::KeyRow> library);
    void closeList();
    List getList() const;

    // Pausa mínima entre dos pedidos a YouTube; las pruebas la acortan.
    void setYouTubeInterval(int milliseconds) { youTubeInterval = milliseconds; }
    void setListIntervals(int youTubeMs, int deezerMs) { listYouTubeInterval = youTubeMs; deezerInterval = deezerMs; }
    static constexpr int maxVideos = 8;
    static constexpr int listYouTubeIntervalMs = 3000;  // al buscar los de una lista, más espaciado
    static constexpr int deezerIntervalMs = 250;        // Deezer permite 50 pedidos cada 5 s

private:
    HttpTransport::Transport transport;
    juce::String language;
    std::atomic<int> youTubeInterval { 1500 };
    std::atomic<int> listYouTubeInterval { listYouTubeIntervalMs };
    std::atomic<int> deezerInterval { deezerIntervalMs };

    mutable juce::CriticalSection lock;
    std::optional<juce::String> pendingQuery;
    std::optional<juce::String> pendingAlbumQuery;
    std::optional<SongSearch::Track> pendingTrack;
    std::deque<juce::String> pendingCovers;
    Results results;
    AlbumResults albumResults;
    std::map<juce::int64, Links> links;
    std::map<juce::String, juce::Image> covers;
    ListReader listReader;

    struct OpenRequest {
        int generation = 0;
        SongLists::Link link;     // vacío: un álbum de la búsqueda
        SongLists::Album album;
    };
    std::optional<OpenRequest> pendingOpen;
    List list;
    std::vector<Database::KeyRow> listLibrary;
    bool listMatchingStopped = false;  // YouTube pidió esperar: el resto de la lista no se busca

    juce::uint32 lastYouTube = 0;
    juce::uint32 youTubeBlockedUntil = 0;
    juce::uint32 lastDeezer = 0;

    void run() override;
    void runSearch(const juce::String& query);
    void runAlbumSearch(const juce::String& query);
    void runResolve(SongSearch::Track track);
    void runCover(const juce::String& url);
    void runOpen(const OpenRequest& request);
    void runOpenDeezer(const OpenRequest& request);
    void runOpenYouTube(const OpenRequest& request);
    void runMatch(int generation, size_t index);
    // La siguiente canción de la lista que falta buscar; false si no hay (o la lista cambió).
    bool nextToMatch(int& generation, size_t& index);
    bool isStale(int generation) const;  // se abrió otra lista (o se cerró)
    // Busca en YouTube Music o YouTube. false si no se pudo (error dice por qué).
    bool askYouTube(const HttpTransport::Request& request, bool music, std::vector<SongSearch::Video>& videos,
                    juce::String& error, int intervalMs);
    HttpTransport::Response send(HttpTransport::Request request);
    HttpTransport::Response sendDeezer(const juce::String& url);  // con la pausa entre pedidos
    void waitSince(juce::uint32 last, int intervalMs);
    void updateList(int generation, const std::function<void(List&)>& change);
    static juce::String describe(const HttpTransport::Response& response);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SongSearcher)
};
