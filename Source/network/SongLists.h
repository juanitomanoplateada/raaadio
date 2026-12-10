#pragma once
#include <JuceHeader.h>
#include "SongSearch.h"
#include "DownloadTools.h"

// Álbumes y playlists para descargar de una vez: un álbum de Deezer (buscado por su nombre o
// pegado su enlace), una playlist de Deezer o una lista de YouTube o YouTube Music (pegado su
// enlace). De Deezer salen los datos bien escritos y la canción se busca en YouTube como una
// suelta; de una lista de YouTube los videos ya están elegidos y a cada uno se le buscan sus
// datos en Deezer (si no aparece, se sacan del título del video). Spotify no: su API pide una
// cuenta Premium. Lógica pura: arma los pedidos y lee las respuestas y lo que imprime yt-dlp;
// quien se conecta es SongSearcher.
namespace SongLists {

constexpr int maxSongs = 100;  // una lista más larga se corta ahí (y se avisa)
// Lo que devuelve quien lee una lista de YouTube si YouTube pidió esperar (no se le pregunta).
constexpr int youTubePaused = -2000;

//==============================================================================
// Enlaces

struct Link {
    enum class Kind {
        None,           // no es un enlace: se busca como texto
        DeezerAlbum,
        DeezerPlaylist,
        DeezerShort,    // deezer.page.link / link.deezer.com: hay que abrirlo para ver adónde lleva
        YouTubeList,    // una playlist, un álbum de YouTube Music o un mix
        Spotify,
        Other           // un enlace que no es de una lista
    };
    Kind kind = Kind::None;
    juce::String id;   // Deezer: el número; YouTube: el id de la lista
    juce::String url;  // la dirección que se le pasa a yt-dlp (YouTube)
};
// Lo que se pegó en el buscador (un texto que no empieza como enlace es una búsqueda).
Link parseLink(const juce::String& text);

//==============================================================================
// Deezer

// Un álbum: resultado de la búsqueda o su detalle.
struct Album {
    juce::int64 id = 0;
    juce::String title, artist, coverUrl, link;
    juce::String recordType;  // "album", "single", "ep", "compile"
    int tracks = 0;
    int year = 0;             // solo en el detalle
    bool explicitLyrics = false;
};

juce::String deezerAlbumSearchUrl(const juce::String& query, int limit = 25);
std::vector<Album> parseDeezerAlbumSearch(const juce::String& json, juce::String& error);

juce::String deezerAlbumUrl(juce::int64 id);
bool parseDeezerAlbum(const juce::String& json, Album& album, juce::String& error);
juce::String deezerAlbumTracksUrl(juce::int64 id, int index);

// La cabecera de una playlist de Deezer.
struct Playlist {
    juce::int64 id = 0;
    juce::String title, owner, coverUrl, link;
    int tracks = 0;
};
juce::String deezerPlaylistUrl(juce::int64 id);
bool parseDeezerPlaylist(const juce::String& json, Playlist& playlist, juce::String& error);
juce::String deezerPlaylistTracksUrl(juce::int64 id, int index);

// Una página de canciones de un álbum o una playlist. more: Deezer tiene otra página.
std::vector<SongSearch::Track> parseDeezerTracks(const juce::String& json, juce::String& error, bool& more);

//==============================================================================
// YouTube (con yt-dlp, sin bajar nada)

// yt-dlp: la lista de videos (hasta maxSongs), una línea por video, sin bajar ni abrir cada uno.
juce::StringArray listArguments(const DownloadTools::Paths& tools, const juce::String& url);

// Un video de la lista.
struct Entry {
    SongSearch::Video video;
    bool available = true;  // un video privado o borrado sigue en la lista, pero no se puede bajar
    int index = 0;          // su lugar en la lista (1, 2...)
};
// Una línea de listArguments ("[raaadio-item] id, duración, título, canal, lista, cantidad,
// lugar", separados por tabuladores). false si la línea no es de un video.
bool parseListLine(const juce::String& line, Entry& entry, juce::String& listTitle, int& listCount);

// Artista y título de un video sin datos de Deezer: "Artista - Título (Video Oficial)", o el
// canal del artista ("Artista - Topic", "ArtistaVEVO") y el título.
struct Guess { juce::String artist, title; };
Guess guessFromVideo(const SongSearch::Video& video);
// La canción hecha con eso, para descargar el video aunque Deezer no la tenga. Su id es
// negativo (no es de Deezer) y no cambia para el mismo video.
SongSearch::Track trackFromVideo(const SongSearch::Video& video);
// Lo que se le pregunta a Deezer por un video.
juce::String deezerQuery(const SongSearch::Video& video);
// La canción de Deezer que es ese video (-1 si ninguna coincide bien): la que más se parece.
int bestDeezerMatch(const std::vector<SongSearch::Track>& candidates, const SongSearch::Video& video, double& score);

//==============================================================================

// Cuánto tardarían en bajar n canciones al ritmo de YouTube (una pausa entre una y otra y no
// más de SongDownload::perHour por hora), en segundos.
int estimateSeconds(int songs);

}
