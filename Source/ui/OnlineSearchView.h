#pragma once
#include <JuceHeader.h>
#include <map>
#include "../library/MusicLibrary.h"
#include "../network/SongSearcher.h"
#include "../network/SongDownloader.h"

// Buscar una canción en internet: los resultados de Deezer (con los que ya están en la
// biblioteca marcados) y, para la elegida, su detalle y sus enlaces de YouTube, del más al
// menos parecido. El enlace se copia o se abre en el navegador; también se puede abrir la
// canción en Deezer o buscarla en Spotify. Con SongDownloader, el video elegido se descarga a
// la biblioteca (por revisar); abajo se ve cómo va la fila de descargas.
//
// También álbumes y playlists: con "Álbumes" se buscan álbumes en Deezer; pegando el enlace de
// un álbum o una playlist (Deezer, YouTube o YouTube Music) se abre la lista. Sus canciones
// aparecen con una casilla: vienen marcadas las que no están en la biblioteca y cuyo video
// coincide bien; se marcan o desmarcan a mano y se descargan todas de una vez (de a una, al
// ritmo de YouTube, y a un solo lote de revisión).
class OnlineSearchView : public juce::Component,
                         public juce::TableListBoxModel,
                         private juce::ChangeListener,
                         private juce::Timer
{
public:
    // transport: para las capturas de la interfaz y las pruebas; por omisión, internet.
    // downloader: puede no haber (entonces no se ofrece descargar).
    OnlineSearchView(MusicLibrary& library, SongDownloader* downloader, HttpTransport::Transport transport = {});
    ~OnlineSearchView() override;

    // Escribe la búsqueda y la hace (un enlace de un álbum o una playlist la abre).
    void search(const juce::String& query);
    // Buscar canciones o álbumes.
    void setAlbumMode(bool albums);
    // Para las capturas y las pruebas: sin las esperas entre búsquedas de una lista.
    void setListIntervals(int youTubeMs, int deezerMs) { searcher.setListIntervals(youTubeMs, deezerMs); }
    std::function<void()> onCloseRequested;
    std::function<void()> onOpenReview;  // lo descargado quedó por revisar

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void lookAndFeelChanged() override;
    bool keyPressed(const juce::KeyPress& key) override;

    int getNumRows() override;
    void paintRowBackground(juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    void selectedRowsChanged(int lastRowSelected) override;
    void returnKeyPressed(int lastRowSelected) override;
    void cellClicked(int rowNumber, int columnId, const juce::MouseEvent& e) override;
    void cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent& e) override;

private:
    MusicLibrary& library;
    SongDownloader* downloader = nullptr;
    SongSearcher searcher;

    // Lo que muestra la tabla de la izquierda.
    enum class Page { Songs, Albums, List };
    Page page = Page::Songs;
    Page pageBeforeList = Page::Songs;  // a dónde vuelve "Volver"
    bool albumMode = false;             // el buscador busca álbumes

    SongSearcher::Results results;
    std::vector<int> ownedIds;           // por fila: la canción de la biblioteca, -1 si no está
    std::vector<Database::KeyRow> libraryKeys;
    int libraryKeysVersion = -1;
    SongSearcher::AlbumResults albumResults;

    // La lista abierta (un álbum o una playlist).
    SongSearcher::List list;
    std::vector<int> listChecks;         // por canción: -1 lo sugerido, 0 desmarcada, 1 marcada
    int listGroupId = 0;                 // su grupo en la fila de descargas
    std::optional<SongLists::Link> pendingLink;  // espera a que se instalen las herramientas

    int detailRow = -1;                  // fila de la tabla en el detalle
    SongSearcher::Links links;
    bool hasLinks = false;
    int chosenVideo = -1;                // índice en links.videos
    std::map<juce::int64, juce::String> chosenVideos;  // canción → el video que eligió el operador

    juce::TextButton songsModeButton, albumsModeButton;
    juce::TextEditor searchBox;
    juce::TextButton searchButton;
    juce::TableListBox table;

    juce::ListBox videoList;
    struct VideoModel : public juce::ListBoxModel {
        explicit VideoModel(OnlineSearchView& o) : owner(o) {}
        int getNumRows() override;
        void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
        void selectedRowsChanged(int lastRowSelected) override;
        void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override;
        OnlineSearchView& owner;
    } videoModel { *this };

    juce::TextEditor linkField;
    juce::TextButton downloadButton, copyButton, youTubeButton, musicButton, deezerButton, spotifyButton, searchYouTubeButton;
    juce::TextButton albumOpenButton, albumDeezerButton;
    juce::TextButton backButton, checkAllButton, checkNoneButton, listCancelButton, listDownloadButton;
    juce::TextButton closeButton;

    // La fila de descargas, en el pie: cómo va, y la acción que corresponde (cancelar,
    // reintentar la instalación, revisar lo descargado).
    double downloadProgress = 0.0;
    juce::ProgressBar downloadBar { downloadProgress };
    juce::TextButton downloadActionButton;
    std::function<void()> downloadAction;
    juce::String downloadText;
    juce::Colour downloadColour;
    struct Ticker : public juce::Timer {  // la cuenta regresiva de la siguiente descarga
        std::function<void()> tick;
        void timerCallback() override { if (tick) tick(); }
    } ticker;

    juce::String footerMessage;
    juce::Colour footerColour;
    juce::uint32 footerUntil = 0;

    juce::Rectangle<int> modeArea, statusArea, tableArea, detailArea, coverArea, infoArea, ownedArea, videosCaptionArea,
                         videoMessageArea, footerArea, listHeaderArea, listCoverArea, listInfoArea, listSummaryArea;

    void startSearch();
    void showPage(Page newPage);
    void configureColumns();
    void showResults();
    void showAlbumResults();
    void showList();
    void showDetail(int row);
    void refreshLinks();
    void chooseVideo(int index);
    void refreshButtons();
    juce::String chosenLink() const;
    void copyLink();
    void flash(const juce::String& message, juce::Colour colour);
    void refreshLibraryKeys();

    // Una fila de la tabla: la canción (resultados o lista) y si ya está en la biblioteca.
    const SongSearch::Track* trackAt(int row) const;
    int ownedAt(int row) const;
    bool isYouTubeItem(int row) const;

    // Álbumes y listas.
    void openAlbum(int row);
    void openLink(const SongLists::Link& link);
    void closeList();
    bool isChecked(int index) const;
    bool canCheck(int index) const;
    void toggleChecked(int index);
    void checkAll(bool checked);
    // El video con que se descargaría (vacío: se busca a su turno).
    SongSearch::Video videoForItem(int index) const;
    // Lo que se bajaría con "Descargar": marcadas y que no estén en la fila ni descargadas.
    std::vector<int> itemsToDownload() const;
    void downloadList();
    void confirmListDownload(int step);
    juce::String listName() const;
    juce::String listStatusText() const;
    juce::String listSummaryText() const;
    juce::String itemChip(int index, juce::Colour& colour) const;
    void refreshListBar();

    // Descargar: el aviso de uso (una vez), las herramientas (si faltan), las dudas (ya la
    // tienes, video dudoso) y a la fila.
    void startDownload();
    void confirmDownload(int step);
    void refreshDownloads();
    std::optional<SongDownloader::Job> currentJob() const;  // la de la canción del detalle
    juce::String problemText(SongDownload::Problem problem, const juce::String& detail) const;
    juce::String jobChip(const SongDownloader::Job& job, juce::Colour& colour) const;

    juce::String statusText() const;
    juce::String errorText(const juce::String& code) const;
    juce::String matchLabel(double score) const;
    juce::Colour matchColour(double score) const;
    juce::String kindLabel(const SongSearch::Video& video) const;
    juce::String recordTypeLabel(const juce::String& type) const;

    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OnlineSearchView)
};

// La búsqueda en su propia ventana (no es modal: la emisora sigue al aire mientras se busca).
class OnlineSearchWindow : public juce::DocumentWindow {
public:
    OnlineSearchWindow(MusicLibrary& library, SongDownloader* downloader, const juce::String& query);
    void closeButtonPressed() override;
    void search(const juce::String& query);

    std::function<void()> onClosed;
    std::function<void()> onOpenReview;

private:
    OnlineSearchView* view = nullptr;
};
