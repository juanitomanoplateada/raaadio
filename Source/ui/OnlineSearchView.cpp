#include "OnlineSearchView.h"
#include "../helpers/External.h"
#include "../helpers/LanguageManager.h"
#include "../helpers/ThemeManager.h"
#include "../helpers/UiStyle.h"
#include "../library/TrackNaming.h"

namespace {
    enum Columns {
        colTitle = 1, colArtist, colAlbum, colLength, colOwned,                   // canciones
        colAlbumName = 11, colAlbumArtist, colAlbumType, colAlbumTracks,           // álbumes
        colCheck = 21, colNumber, colItemTitle, colItemArtist, colItemLength, colItemState  // una lista
    };
    constexpr int padding = 16, detailWidth = 440, coverSize = 112, videoRowHeight = 52;
    constexpr int listHeaderHeight = 64, listBarHeight = 38, listCoverSize = 56;
    constexpr int resolveDelayMs = 350;  // al recorrer la lista con las flechas, solo se pide la que queda

    juce::String dot() { return juce::String::fromUTF8("  \xc2\xb7  "); }
    juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }

    void styleSegment(juce::TextButton& b, int edges) {
        b.getProperties().set("toggleStyle", "soft");
        b.setConnectedEdges(edges);
    }

    void drawCover(juce::Graphics& g, const juce::Image& image, juce::Rectangle<float> area, float radius, const juce::String& icon) {
        auto& t = ThemeManager::getInstance();
        if (image.isValid()) {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRoundedRectangle(area, radius);
            g.reduceClipRegion(clip);
            g.drawImage(image, area, juce::RectanglePlacement::fillDestination);
        } else {
            g.setColour(t.getRaisedColour());
            g.fillRoundedRectangle(area, radius);
            const float s = juce::jmin(40.0f, area.getWidth() * 0.4f);
            UiStyle::drawIcon(g, icon, area.withSizeKeepingCentre(s, s), t.getMutedTextColour());
        }
    }
}

OnlineSearchView::OnlineSearchView(MusicLibrary& lib, SongDownloader* songDownloader, HttpTransport::Transport transport)
    : library(lib), downloader(songDownloader), searcher(std::move(transport), LanguageManager::getInstance().getCurrentLanguage())
{
    for (auto* b : { &songsModeButton, &albumsModeButton }) addAndMakeVisible(*b);
    styleSegment(songsModeButton, juce::Button::ConnectedOnRight);
    styleSegment(albumsModeButton, juce::Button::ConnectedOnLeft);
    songsModeButton.setToggleState(true, juce::dontSendNotification);
    songsModeButton.onClick = [this] { setAlbumMode(false); };
    albumsModeButton.onClick = [this] { setAlbumMode(true); };

    addAndMakeVisible(searchBox);
    searchBox.setIndents(34, 0);
    searchBox.setJustification(juce::Justification::centredLeft);
    searchBox.onReturnKey = [this] { startSearch(); };
    searchBox.onEscapeKey = [this] { searchBox.clear(); };

    addAndMakeVisible(searchButton);
    UiStyle::setVariant(searchButton, "primary");
    UiStyle::setIcon(searchButton, "search");
    searchButton.onClick = [this] { startSearch(); };

    addAndMakeVisible(table);
    table.setModel(this);
    UiStyle::styleTable(table);
    table.setRowHeight(30);
    configureColumns();

    addAndMakeVisible(videoList);
    videoList.setModel(&videoModel);
    videoList.setRowHeight(videoRowHeight);

    addAndMakeVisible(linkField);
    linkField.setReadOnly(true);
    linkField.setCaretVisible(false);
    linkField.setIndents(10, 0);
    linkField.setJustification(juce::Justification::centredLeft);

    for (auto* b : { &downloadButton, &copyButton, &youTubeButton, &musicButton, &deezerButton, &spotifyButton, &searchYouTubeButton,
                     &albumOpenButton, &albumDeezerButton, &backButton, &checkAllButton, &checkNoneButton, &listCancelButton,
                     &listDownloadButton })
        addChildComponent(*b);
    UiStyle::setVariant(downloadButton, "primary");
    UiStyle::setIcon(downloadButton, "import");
    UiStyle::setIcon(copyButton, "link");
    UiStyle::setIcon(searchYouTubeButton, "search");
    downloadButton.onClick = [this] { startDownload(); };
    copyButton.onClick = [this] { copyLink(); };
    youTubeButton.onClick = [this] {
        if (chosenVideo >= 0) External::openUrl(SongSearch::youTubeUrl(links.videos[(size_t) chosenVideo].id));
    };
    musicButton.onClick = [this] {
        if (chosenVideo >= 0) External::openUrl(SongSearch::youTubeMusicUrl(links.videos[(size_t) chosenVideo].id));
    };
    deezerButton.onClick = [this] {
        if (hasLinks && links.track.id > 0)
            External::openUrl(links.track.link.isNotEmpty() ? links.track.link : "https://www.deezer.com/track/" + juce::String(links.track.id));
    };
    spotifyButton.onClick = [this] { if (hasLinks) External::openUrl(SongSearch::spotifySearchUrl(links.track)); };
    searchYouTubeButton.onClick = [this] { if (hasLinks) External::openUrl(SongSearch::youTubeSearchPageUrl(links.track)); };

    // Álbumes: abrir el elegido (sus canciones) o verlo en Deezer.
    UiStyle::setVariant(albumOpenButton, "primary");
    UiStyle::setIcon(albumOpenButton, "list");
    albumOpenButton.onClick = [this] { openAlbum(detailRow); };
    albumDeezerButton.onClick = [this] {
        if (page == Page::Albums && detailRow >= 0 && detailRow < (int) albumResults.albums.size()) {
            const auto& a = albumResults.albums[(size_t) detailRow];
            External::openUrl(a.link.isNotEmpty() ? a.link : "https://www.deezer.com/album/" + juce::String(a.id));
        }
    };

    // Una lista: volver, marcar todas o ninguna, descargar las marcadas, cancelar las que faltan.
    UiStyle::setVariant(backButton, "ghost");
    UiStyle::setIcon(backButton, "chevron-left");
    backButton.onClick = [this] { closeList(); };
    for (auto* b : { &checkAllButton, &checkNoneButton, &listCancelButton }) UiStyle::setVariant(*b, "ghost");
    checkAllButton.onClick = [this] { checkAll(true); };
    checkNoneButton.onClick = [this] { checkAll(false); };
    UiStyle::setVariant(listDownloadButton, "primary");
    UiStyle::setIcon(listDownloadButton, "import");
    listDownloadButton.onClick = [this] { downloadList(); };
    UiStyle::setIcon(listCancelButton, "close");
    listCancelButton.onClick = [this] { if (downloader != nullptr && listGroupId > 0) downloader->cancelGroup(listGroupId); };

    addAndMakeVisible(closeButton);
    UiStyle::setVariant(closeButton, "ghost");
    closeButton.onClick = [this] { if (onCloseRequested) onCloseRequested(); };

    addChildComponent(downloadBar);
    downloadBar.setPercentageDisplay(false);  // el porcentaje va en el texto
    addChildComponent(downloadActionButton);
    UiStyle::setVariant(downloadActionButton, "ghost");
    downloadActionButton.onClick = [this] { if (downloadAction) downloadAction(); };

    searcher.addChangeListener(this);
    if (downloader != nullptr) {
        downloader->addChangeListener(this);
        // Las listas de YouTube se leen con el yt-dlp de las descargas.
        searcher.setListReader([d = downloader](const juce::String& url, const ProcessRunner::LineCallback& onLine,
                                                const ProcessRunner::StopCheck& shouldStop) {
            return d->readList(url, onLine, shouldStop);
        });
        ticker.tick = [this] { refreshDownloads(); };
        ticker.startTimer(1000);
    }
    setWantsKeyboardFocus(true);
    lookAndFeelChanged();
    refreshDownloads();
}

OnlineSearchView::~OnlineSearchView() {
    stopTimer();
    ticker.stopTimer();
    searcher.removeChangeListener(this);
    if (downloader != nullptr) downloader->removeChangeListener(this);
    table.setModel(nullptr);
    videoList.setModel(nullptr);
}

//==============================================================================
// Búsqueda

void OnlineSearchView::search(const juce::String& query) {
    searchBox.setText(query.trim(), false);
    startSearch();
}

void OnlineSearchView::setAlbumMode(bool albums) {
    albumMode = albums;
    songsModeButton.setToggleState(!albums, juce::dontSendNotification);
    albumsModeButton.setToggleState(albums, juce::dontSendNotification);
    lookAndFeelChanged();  // el texto de ayuda del buscador
    // Con algo escrito, se busca en el otro modo; si no, se muestra lo último de ese modo.
    if (searchBox.getText().trim().isNotEmpty() && SongLists::parseLink(searchBox.getText()).kind == SongLists::Link::Kind::None) {
        const auto query = searchBox.getText().trim();
        const bool already = albums ? albumResults.query == query : results.query == query;
        if (!already) {
            startSearch();
            return;
        }
    }
    if (page != Page::List) showPage(albums ? Page::Albums : Page::Songs);
    searchBox.grabKeyboardFocus();
}

void OnlineSearchView::startSearch() {
    const auto query = searchBox.getText().trim();
    if (query.isEmpty()) {
        searchBox.grabKeyboardFocus();
        return;
    }
    // Un enlace de un álbum o una playlist se abre; un texto se busca.
    const auto link = SongLists::parseLink(query);
    if (link.kind != SongLists::Link::Kind::None) {
        openLink(link);
        return;
    }
    if (albumMode) {
        searcher.searchAlbums(query);
        albumResults.working = true;
        showPage(Page::Albums);
    } else {
        searcher.search(query);
        results.working = true;
        showPage(Page::Songs);
    }
    repaint();
}

void OnlineSearchView::showPage(Page newPage) {
    if (page == Page::List && newPage != Page::List) {
        searcher.closeList();  // deja de buscar los de la lista (lo que ya está en la fila sigue)
        list = searcher.getList();
    }
    const bool changed = page != newPage;
    page = newPage;
    if (changed) {
        configureColumns();
        detailRow = -1;
        hasLinks = false;
        chosenVideo = -1;
        links = {};
    }
    switch (page) {
        case Page::Songs:  if (changed) showResults(); break;
        case Page::Albums: if (changed) showAlbumResults(); break;
        case Page::List:   showList(); break;
    }
    refreshListBar();
    refreshButtons();
}

void OnlineSearchView::configureColumns() {
    auto& header = table.getHeader();
    header.removeAllColumns();
    const int fixed = juce::TableHeaderComponent::notResizableOrSortable;
    const int flexible = juce::TableHeaderComponent::notSortable;
    switch (page) {
        case Page::Songs:
            header.addColumn(TRANS("header_title"), colTitle, 220, 120, -1, flexible);
            header.addColumn(TRANS("header_artist"), colArtist, 160, 90, -1, flexible);
            header.addColumn(TRANS("online_search_col_album"), colAlbum, 160, 80, -1, flexible);
            header.addColumn(TRANS("header_length"), colLength, 70, 60, 80, fixed);
            header.addColumn(TRANS("online_search_col_owned"), colOwned, 120, 100, 140, fixed);
            break;
        case Page::Albums:
            header.addColumn(TRANS("online_album_col_album"), colAlbumName, 240, 120, -1, flexible);
            header.addColumn(TRANS("header_artist"), colAlbumArtist, 180, 90, -1, flexible);
            header.addColumn(TRANS("online_album_col_type"), colAlbumType, 110, 90, 130, fixed);
            header.addColumn(TRANS("online_album_col_tracks"), colAlbumTracks, 90, 70, 110, fixed);
            break;
        case Page::List:
            header.addColumn({}, colCheck, 36, 36, 36, fixed);
            header.addColumn("#", colNumber, 40, 40, 48, fixed);
            header.addColumn(TRANS("header_title"), colItemTitle, 220, 110, -1, flexible);
            header.addColumn(TRANS("header_artist"), colItemArtist, 160, 80, -1, flexible);
            header.addColumn(TRANS("header_length"), colItemLength, 84, 84, 84, fixed);
            header.addColumn(TRANS("online_list_col_state"), colItemState, 130, 110, 150, fixed);
            break;
    }
    table.updateContent();
}

void OnlineSearchView::refreshLibraryKeys() {
    // Las claves de la biblioteca, para marcar lo que ya está (se recargan si cambió).
    if (library.getCatalogVersion() != libraryKeysVersion) {
        libraryKeysVersion = library.getCatalogVersion();
        libraryKeys = library.withDatabase([](Database& db) { return db.getMusicKeys(); });
    }
}

void OnlineSearchView::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (downloader != nullptr && source == downloader) {
        refreshDownloads();
        return;
    }
    const auto latest = searcher.getResults();
    if (latest.generation != results.generation) {
        results = latest;
        if (page == Page::Songs) showResults();
    } else if (latest.working != results.working) {
        results.working = latest.working;
        repaint();
    }

    const auto latestAlbums = searcher.getAlbumResults();
    if (latestAlbums.generation != albumResults.generation) {
        albumResults = latestAlbums;
        if (page == Page::Albums) showAlbumResults();
    } else if (latestAlbums.working != albumResults.working) {
        albumResults.working = latestAlbums.working;
        repaint();
    }

    const auto latestList = searcher.getList();
    if (latestList.generation != list.generation || latestList.revision != list.revision) {
        list = latestList;
        if (page == Page::List) showList();
    }
    refreshLinks();
    repaint();  // una carátula que llegó
}

void OnlineSearchView::showResults() {
    refreshLibraryKeys();
    ownedIds.clear();
    for (const auto& t : results.tracks) ownedIds.push_back(SongSearch::findInLibrary(t, libraryKeys));

    detailRow = -1;
    hasLinks = false;
    chosenVideo = -1;
    table.updateContent();
    table.deselectAllRows();
    if (!results.tracks.empty()) table.selectRow(0);  // la más probable, con su enlace de una vez
    else showDetail(-1);
    repaint();
}

void OnlineSearchView::showAlbumResults() {
    detailRow = -1;
    table.updateContent();
    table.deselectAllRows();
    if (!albumResults.albums.empty()) table.selectRow(0);
    else showDetail(-1);
    repaint();
}

void OnlineSearchView::showList() {
    // Las marcas se conservan mientras sea la misma lista.
    if (listChecks.size() != list.items.size()) listChecks.resize(list.items.size(), -1);
    table.updateContent();
    if (detailRow >= (int) list.items.size()) showDetail(-1);
    table.repaint();
    refreshListBar();
    resized();
    repaint();
}

const SongSearch::Track* OnlineSearchView::trackAt(int row) const {
    if (row < 0) return nullptr;
    if (page == Page::Songs && row < (int) results.tracks.size()) return &results.tracks[(size_t) row];
    if (page == Page::List && row < (int) list.items.size()) return &list.items[(size_t) row].track;
    return nullptr;
}

int OnlineSearchView::ownedAt(int row) const {
    if (row < 0) return -1;
    if (page == Page::Songs) return row < (int) ownedIds.size() ? ownedIds[(size_t) row] : -1;
    if (page == Page::List) return row < (int) list.items.size() ? list.items[(size_t) row].ownedId : -1;
    return -1;
}

bool OnlineSearchView::isYouTubeItem(int row) const {
    return page == Page::List && list.source == SongSearcher::List::Source::YouTube && row >= 0 && row < (int) list.items.size();
}

void OnlineSearchView::showDetail(int row) {
    detailRow = row;
    hasLinks = false;
    chosenVideo = -1;
    links = {};
    if (page == Page::Albums) {
        if (row < 0 || row >= (int) albumResults.albums.size()) detailRow = -1;
        else searcher.requestCover(albumResults.albums[(size_t) row].coverUrl);
    } else if (const auto* t = trackAt(row)) {
        links.track = *t;
        hasLinks = true;
        // Se pide un momento después: si se recorre la lista con las flechas, no se pide cada una.
        if (!isYouTubeItem(row)) startTimer(resolveDelayMs);
    } else {
        detailRow = -1;
    }
    refreshLinks();
}

void OnlineSearchView::timerCallback() {
    stopTimer();
    if (const auto* t = trackAt(detailRow); t != nullptr && !isYouTubeItem(detailRow))
        searcher.resolve(*t);
    refreshLinks();
}

void OnlineSearchView::refreshLinks() {
    if (page != Page::Albums && detailRow >= 0) {
        if (isYouTubeItem(detailRow)) {
            // Una lista de YouTube: su video es el elegido.
            const auto& item = list.items[(size_t) detailRow];
            links.track = item.track;
            links.videos = { item.video };
            links.state = SongSearcher::Links::State::Done;
            links.error = {};
            searcher.requestCover(item.track.coverUrl);
            links.cover = searcher.getCover(item.track.coverUrl);
        } else if (const auto* t = trackAt(detailRow)) {
            SongSearcher::Links latest;
            if (searcher.getLinks(t->id, latest)) links = latest;
        }
        // Sin carátula propia (un video sin datos de Deezer), la de la lista.
        if (!links.cover.isValid() && page == Page::List) links.cover = searcher.getCover(list.coverUrl);
        // El mejor, salvo que el operador haya elegido otro para esta canción.
        chosenVideo = links.videos.empty() ? -1 : 0;
        if (const auto it = chosenVideos.find(links.track.id); it != chosenVideos.end())
            for (size_t i = 0; i < links.videos.size(); ++i)
                if (links.videos[i].id == it->second) chosenVideo = (int) i;
    }
    videoList.updateContent();
    if (chosenVideo >= 0) videoList.selectRow(chosenVideo, false, true);
    else videoList.deselectAllRows();
    videoList.repaint();
    refreshButtons();
}

void OnlineSearchView::chooseVideo(int index) {
    if (!hasLinks || index < 0 || index >= (int) links.videos.size() || index == chosenVideo) return;
    chosenVideo = index;
    chosenVideos[links.track.id] = links.videos[(size_t) index].id;
    if (page == Page::List) {
        table.repaint();
        refreshListBar();
    }
    refreshButtons();
}

juce::String OnlineSearchView::chosenLink() const {
    return hasLinks && chosenVideo >= 0 && chosenVideo < (int) links.videos.size()
         ? SongSearch::youTubeUrl(links.videos[(size_t) chosenVideo].id) : juce::String();
}

void OnlineSearchView::refreshButtons() {
    const bool albums = page == Page::Albums;
    const bool video = chosenLink().isNotEmpty();
    const bool done = hasLinks && links.state != SongSearcher::Links::State::Pending;
    if (linkField.getText() != chosenLink()) {
        linkField.setText(chosenLink(), false);
        linkField.setCaretPosition(0);  // que se vea desde "https://"
    }
    const bool songDetail = hasLinks && !albums;
    linkField.setVisible(songDetail);
    videoList.setVisible(!albums);
    for (auto* b : { &copyButton, &youTubeButton, &musicButton }) {
        b->setVisible(songDetail);
        b->setEnabled(video);
    }
    deezerButton.setVisible(songDetail);
    deezerButton.setEnabled(links.track.id > 0);  // una canción de YouTube sin datos de Deezer no está allá
    spotifyButton.setVisible(songDetail);
    searchYouTubeButton.setVisible(songDetail && done && links.videos.empty());
    albumOpenButton.setVisible(albums && detailRow >= 0);
    albumDeezerButton.setVisible(albums && detailRow >= 0);

    // Descargar, o lo que corresponde según cómo va la descarga de esta canción. En una lista,
    // se descarga con las casillas.
    downloadButton.setVisible(songDetail && page == Page::Songs && downloader != nullptr);
    if (downloadButton.isVisible()) {
        const auto job = currentJob();
        auto text = TRANS("online_download_btn");
        auto variant = juce::String("primary");
        auto icon = juce::String("import");
        bool enabled = video;
        if (job.has_value()) {
            switch (job->state) {
                case SongDownloader::State::Queued:
                case SongDownloader::State::Downloading:
                    text = TRANS("online_download_cancel");
                    variant = "";
                    icon = "close";
                    enabled = true;
                    break;
                case SongDownloader::State::Importing:
                    text = TRANS("online_download_importing");
                    variant = "";
                    enabled = false;
                    break;
                case SongDownloader::State::Done:
                    text = TRANS("online_download_review");
                    variant = "success";
                    icon = "list";
                    enabled = true;
                    break;
                case SongDownloader::State::Duplicate:
                    text = TRANS("online_download_duplicate");
                    variant = "";
                    icon = "list";
                    enabled = false;
                    break;
                case SongDownloader::State::Failed:
                    text = TRANS("online_download_retry");
                    variant = "warning";
                    icon = "refresh";
                    enabled = true;
                    break;
                case SongDownloader::State::Cancelled:
                    break;
            }
        }
        downloadButton.setButtonText(text);
        UiStyle::setVariant(downloadButton, variant);
        UiStyle::setIcon(downloadButton, icon);
        downloadButton.setEnabled(enabled);
    }
    resized();
    repaint();
}

void OnlineSearchView::copyLink() {
    const auto link = chosenLink();
    if (link.isEmpty()) return;
    External::copyText(link);
    flash(TRANS("online_search_copied").replace("%1", link), ThemeManager::getInstance().getSuccessColour());
}

void OnlineSearchView::flash(const juce::String& message, juce::Colour colour) {
    footerMessage = message;
    footerColour = colour;
    footerUntil = juce::Time::getMillisecondCounter() + 6000;
    repaint(footerArea);
    juce::Component::SafePointer<OnlineSearchView> safe(this);
    juce::Timer::callAfterDelay(6100, [safe] {
        if (safe != nullptr && juce::Time::getMillisecondCounter() >= safe->footerUntil) {
            safe->footerMessage = {};
            safe->repaint(safe->footerArea);
        }
    });
}

//==============================================================================
// Álbumes y listas

void OnlineSearchView::openAlbum(int row) {
    if (row < 0 || row >= (int) albumResults.albums.size()) return;
    refreshLibraryKeys();
    pageBeforeList = Page::Albums;
    listChecks.clear();
    listGroupId = 0;
    searcher.openAlbum(albumResults.albums[(size_t) row], libraryKeys);
    list = searcher.getList();
    showPage(Page::List);
}

void OnlineSearchView::openLink(const SongLists::Link& link) {
    auto& t = ThemeManager::getInstance();
    using K = SongLists::Link::Kind;
    switch (link.kind) {
        case K::Spotify:     flash(TRANS("online_link_spotify"), t.getWarningColour()); return;
        case K::DeezerShort: flash(TRANS("online_link_deezer_short"), t.getWarningColour()); return;
        case K::Other:       flash(TRANS("online_link_other"), t.getWarningColour()); return;
        case K::None:        return;
        case K::DeezerAlbum:
        case K::DeezerPlaylist:
        case K::YouTubeList: break;
    }

    // Una lista de YouTube se lee con yt-dlp: si falta, primero se instala.
    if (link.kind == K::YouTubeList) {
        if (downloader == nullptr) {
            flash(TRANS("online_list_error_tools"), t.getWarningColour());
            return;
        }
        const auto status = downloader->getStatus();
        if (status.installing) {
            pendingLink = link;
            flash(TRANS("online_list_waiting_tools"), t.getSecondaryTextColour());
            return;
        }
        if (const auto missing = downloader->getMissingTools(); !missing.empty()) {
            juce::StringArray names;
            for (const auto& a : missing) names.add(a.name);
            juce::Component::SafePointer<OnlineSearchView> safe(this);
            juce::AlertWindow::showOkCancelBox(juce::AlertWindow::QuestionIcon, TRANS("online_tools_title"),
                TRANS("online_tools_text").replace("%1", names.joinIntoString(", "))
                                          .replace("%2", juce::String(DownloadTools::totalMegabytes(missing)))
                                          .replace("%3", DownloadTools::defaultFolder().getFullPathName()),
                TRANS("online_tools_install"), TRANS("cancel"), this,
                juce::ModalCallbackFunction::create([safe, link](int answer) {
                    if (safe == nullptr || answer != 1) return;
                    safe->pendingLink = link;
                    safe->downloader->installTools();
                }));
            return;
        }
    }

    refreshLibraryKeys();
    if (page != Page::List) pageBeforeList = page;
    listChecks.clear();
    listGroupId = 0;
    searcher.openLink(link, libraryKeys);
    list = searcher.getList();
    if (page == Page::List) {
        detailRow = -1;
        hasLinks = false;
        links = {};
        table.deselectAllRows();
    }
    showPage(Page::List);
}

void OnlineSearchView::closeList() {
    showPage(pageBeforeList == Page::Albums ? Page::Albums : Page::Songs);
}

bool OnlineSearchView::canCheck(int index) const {
    if (index < 0 || index >= (int) list.items.size()) return false;
    const auto& item = list.items[(size_t) index];
    if (list.source == SongSearcher::List::Source::YouTube) return item.available;
    // De Deezer: si YouTube no la tiene, no hay qué bajar.
    SongSearcher::Links known;
    return !(searcher.getLinks(item.track.id, known) && known.state == SongSearcher::Links::State::Done && known.videos.empty());
}

bool OnlineSearchView::isChecked(int index) const {
    if (!canCheck(index)) return false;
    if (index < (int) listChecks.size() && listChecks[(size_t) index] >= 0) return listChecks[(size_t) index] == 1;
    // Lo sugerido: lo que no está en la biblioteca y (de Deezer) cuyo video coincide bien o
    // todavía no se buscó (se buscará a su turno y se baja solo si coincide).
    const auto& item = list.items[(size_t) index];
    if (item.ownedId >= 0) return false;
    if (list.source == SongSearcher::List::Source::YouTube) return true;
    SongSearcher::Links known;
    if (searcher.getLinks(item.track.id, known) && known.state != SongSearcher::Links::State::Pending) {
        if (chosenVideos.count(item.track.id) > 0) return true;
        return !known.videos.empty() && known.videos.front().score >= SongSearch::goodMatch;
    }
    return item.state != SongSearcher::ListItem::State::Error;
}

void OnlineSearchView::toggleChecked(int index) {
    if (!canCheck(index)) return;
    if (listChecks.size() != list.items.size()) listChecks.resize(list.items.size(), -1);
    listChecks[(size_t) index] = isChecked(index) ? 0 : 1;
    table.repaintRow(index);
    refreshListBar();
}

void OnlineSearchView::checkAll(bool checked) {
    listChecks.assign(list.items.size(), checked ? 1 : 0);
    table.repaint();
    refreshListBar();
}

SongSearch::Video OnlineSearchView::videoForItem(int index) const {
    if (index < 0 || index >= (int) list.items.size()) return {};
    const auto& item = list.items[(size_t) index];
    if (list.source == SongSearcher::List::Source::YouTube) return item.video;
    SongSearcher::Links known;
    if (searcher.getLinks(item.track.id, known) && !known.videos.empty()) {
        if (const auto it = chosenVideos.find(item.track.id); it != chosenVideos.end())
            for (const auto& v : known.videos)
                if (v.id == it->second) return v;
        return known.videos.front();
    }
    return {};  // se busca a su turno
}

std::vector<int> OnlineSearchView::itemsToDownload() const {
    std::vector<int> indices;
    // Una lista de YouTube se baja cuando ya se buscaron sus datos en Deezer (es rápido).
    if (list.source == SongSearcher::List::Source::YouTube && list.state != SongSearcher::List::State::Done) return indices;
    for (int i = 0; i < (int) list.items.size(); ++i) {
        if (!isChecked(i)) continue;
        if (downloader != nullptr)
            if (const auto job = downloader->jobForTrack(list.items[(size_t) i].track.id);
                job.has_value() && job->state != SongDownloader::State::Failed && job->state != SongDownloader::State::Cancelled)
                continue;  // ya está en la fila o ya se bajó
        indices.push_back(i);
    }
    return indices;
}

juce::String OnlineSearchView::listName() const {
    if (list.source == SongSearcher::List::Source::DeezerAlbum && list.owner.isNotEmpty())
        return list.owner + " - " + list.title;
    return TRANS("online_list_group_playlist").replace("%1", list.title);
}

void OnlineSearchView::downloadList() {
    confirmListDownload(0);
}

void OnlineSearchView::confirmListDownload(int step) {
    if (downloader == nullptr || page != Page::List) return;
    const auto indices = itemsToDownload();
    if (indices.empty()) return;
    juce::Component::SafePointer<OnlineSearchView> safe(this);
    auto ask = [this, safe](juce::MessageBoxIconType icon, const juce::String& title, const juce::String& text,
                            const juce::String& ok, const std::function<void()>& onOk) {
        juce::AlertWindow::showOkCancelBox(icon, title, text, ok, TRANS("cancel"), this,
            juce::ModalCallbackFunction::create([safe, onOk](int answer) { if (safe != nullptr && answer == 1) onOk(); }));
    };

    // 1. El aviso de derechos y términos de uso, una vez por emisora.
    if (step <= 0 && !downloader->isAcknowledged()) {
        ask(juce::AlertWindow::WarningIcon, TRANS("online_download_notice_title"), TRANS("online_download_notice"),
            TRANS("online_download_notice_ok"), [safe] { safe->downloader->acknowledge(); safe->confirmListDownload(1); });
        return;
    }
    // 2. Las herramientas, si faltan: se instalan y las canciones esperan su turno.
    if (step <= 1) {
        const auto missing = downloader->getMissingTools();
        if (!missing.empty() && !downloader->getStatus().installing) {
            juce::StringArray names;
            for (const auto& a : missing) names.add(a.name);
            ask(juce::AlertWindow::QuestionIcon, TRANS("online_tools_title"),
                TRANS("online_tools_text").replace("%1", names.joinIntoString(", "))
                                          .replace("%2", juce::String(DownloadTools::totalMegabytes(missing)))
                                          .replace("%3", DownloadTools::defaultFolder().getFullPathName()),
                TRANS("online_tools_install"), [safe] { safe->downloader->installTools(); safe->confirmListDownload(2); });
            return;
        }
    }
    // 3. Muchas canciones: cuánto van a tardar (el ritmo de YouTube no se puede apurar).
    if (step <= 2 && (int) indices.size() > SongDownload::perHour) {
        ask(juce::AlertWindow::InfoIcon, TRANS("online_list_long_title"),
            TRANS("online_list_long").replace("%1", juce::String((int) indices.size()))
                                     .replace("%2", UiStyle::formatLongDuration(SongLists::estimateSeconds((int) indices.size())))
                                     .replace("%3", juce::String(SongDownload::perHour)),
            TRANS("online_list_download").replace("%1", juce::String((int) indices.size())),
            [safe] { safe->confirmListDownload(3); });
        return;
    }

    // Todas al mismo grupo: entran a la biblioteca en un solo lote.
    if (listGroupId <= 0 || !downloader->getGroup(listGroupId).has_value())
        listGroupId = downloader->startGroup(listName());
    int added = 0;
    for (const int i : indices) {
        auto track = list.items[(size_t) i].track;
        SongSearcher::Links known;
        if (searcher.getLinks(track.id, known) && known.state == SongSearcher::Links::State::Done && known.track.id == track.id) {
            // Con el detalle de Deezer (año, invitados) si ya se pidió.
            const int position = track.position;
            track = known.track;
            track.position = position;
        }
        if (downloader->enqueue(track, videoForItem(i), listGroupId) > 0) ++added;
    }
    if (added > 0)
        flash(TRANS("online_list_queued").replace("%1", juce::String(added)), ThemeManager::getInstance().getSuccessColour());
    refreshDownloads();
}

juce::String OnlineSearchView::listStatusText() const {
    using S = SongSearcher::List::State;
    const int n = (int) list.items.size();
    switch (list.state) {
        case S::None:    return {};
        case S::Loading: return TRANS("online_list_loading");
        case S::Error:   return TRANS("online_list_error").replace("%1", errorText(list.error));
        case S::Matching:
            if (list.error == "youtube_wait") return TRANS("online_list_youtube_wait");
            return TRANS(list.source == SongSearcher::List::Source::YouTube ? "online_list_matching_deezer" : "online_list_matching_youtube")
                       .replace("%1", juce::String(list.checked)).replace("%2", juce::String(n));
        case S::Done:
            if (list.error == "youtube_wait") return TRANS("online_list_youtube_wait");
            if (list.total > n) return TRANS("online_list_truncated").replace("%1", juce::String(list.total)).replace("%2", juce::String(n));
            return {};
    }
    return {};
}

juce::String OnlineSearchView::listSummaryText() const {
    juce::StringArray parts;
    // Cómo va lo que ya se mandó a la fila.
    if (downloader != nullptr && listGroupId > 0) {
        int queued = 0, done = 0, failed = 0;
        for (const auto& j : downloader->getJobs(SongDownloader::Kind::Song)) {
            if (j.groupId != listGroupId) continue;
            if (j.state == SongDownloader::State::Done || j.state == SongDownloader::State::Duplicate) ++done;
            else if (j.state == SongDownloader::State::Failed) ++failed;
            else if (!j.isFinished()) ++queued;
        }
        if (queued > 0) parts.add(TRANS("online_list_in_queue").replace("%1", juce::String(queued)));
        if (done > 0) parts.add(TRANS("online_list_done").replace("%1", juce::String(done)));
        if (failed > 0) parts.add(TRANS("online_list_failed").replace("%1", juce::String(failed)));
    }
    const int n = (int) itemsToDownload().size();
    if (n > 0)
        parts.add(TRANS(n == 1 ? "online_list_checked_one" : "online_list_checked").replace("%1", juce::String(n))
                  + ", " + TRANS("online_list_about").replace("%1", UiStyle::formatLongDuration(SongLists::estimateSeconds(n))));
    else if (parts.isEmpty() && !list.items.empty())
        parts.add(TRANS("online_list_none_checked"));
    return parts.joinIntoString(dot());
}

juce::String OnlineSearchView::itemChip(int index, juce::Colour& colour) const {
    auto& t = ThemeManager::getInstance();
    const auto& item = list.items[(size_t) index];
    if (downloader != nullptr)
        if (const auto job = downloader->jobForTrack(item.track.id); job.has_value())
            if (const auto text = jobChip(*job, colour); text.isNotEmpty()) return text;
    if (item.ownedId >= 0) {
        colour = t.getSuccessColour();
        return TRANS("online_search_owned_chip");
    }
    colour = t.getMutedTextColour();
    if (list.source == SongSearcher::List::Source::YouTube) {
        if (!item.available) return TRANS("online_list_unavailable");
        if (item.state == SongSearcher::ListItem::State::Pending) return TRANS("online_list_reading");
        if (item.fromDeezer) {
            colour = t.getSuccessColour();
            return TRANS("online_list_data_deezer");
        }
        return TRANS("online_list_data_video");
    }
    SongSearcher::Links known;
    if (!searcher.getLinks(item.track.id, known) || known.state == SongSearcher::Links::State::Pending)
        return item.state == SongSearcher::ListItem::State::Error ? TRANS("online_list_search_error") : TRANS("online_list_to_search");
    if (known.videos.empty())
        return known.error.isNotEmpty() ? TRANS("online_list_search_error") : TRANS("online_chip_no_match");
    double score = known.videos.front().score;
    if (const auto it = chosenVideos.find(item.track.id); it != chosenVideos.end())
        for (const auto& v : known.videos)
            if (v.id == it->second) score = v.score;
    colour = matchColour(score);
    return matchLabel(score);
}

void OnlineSearchView::refreshListBar() {
    const bool onList = page == Page::List;
    backButton.setVisible(onList);
    checkAllButton.setVisible(onList && !list.items.empty());
    checkNoneButton.setVisible(onList && !list.items.empty());
    const int n = onList ? (int) itemsToDownload().size() : 0;
    listDownloadButton.setVisible(onList && downloader != nullptr && !list.items.empty());
    listDownloadButton.setEnabled(n > 0);
    listDownloadButton.setButtonText(TRANS("online_list_download").replace("%1", juce::String(n)));
    bool pending = false;
    if (onList && downloader != nullptr && listGroupId > 0)
        for (const auto& j : downloader->getJobs(SongDownloader::Kind::Song))
            pending = pending || (j.groupId == listGroupId && !j.isFinished());
    const bool layoutChanged = pending != listCancelButton.isVisible();
    listCancelButton.setVisible(pending);
    if (layoutChanged) resized();
    repaint(tableArea.getUnion(listHeaderArea).getUnion(listSummaryArea));
}

//==============================================================================
// Descargas

std::optional<SongDownloader::Job> OnlineSearchView::currentJob() const {
    if (downloader == nullptr || !hasLinks) return std::nullopt;
    auto job = downloader->jobForTrack(links.track.id);
    if (job.has_value() && job->state == SongDownloader::State::Cancelled) return std::nullopt;
    return job;
}

void OnlineSearchView::startDownload() {
    if (downloader == nullptr || !hasLinks) return;
    if (const auto job = currentJob(); job.has_value()) {
        switch (job->state) {
            case SongDownloader::State::Queued:
            case SongDownloader::State::Downloading: downloader->cancel(job->id); return;
            case SongDownloader::State::Done:        if (onOpenReview) onOpenReview(); return;
            case SongDownloader::State::Failed:      downloader->retry(job->id); return;
            default: return;
        }
    }
    confirmDownload(0);
}

void OnlineSearchView::confirmDownload(int step) {
    if (downloader == nullptr || !hasLinks || chosenVideo < 0 || chosenVideo >= (int) links.videos.size()) return;
    juce::Component::SafePointer<OnlineSearchView> safe(this);
    // Cada pregunta, si se acepta, sigue con la siguiente.
    auto ask = [this, safe](juce::MessageBoxIconType icon, const juce::String& title, const juce::String& text,
                            const juce::String& ok, const std::function<void()>& onOk) {
        juce::AlertWindow::showOkCancelBox(icon, title, text, ok, TRANS("cancel"), this,
            juce::ModalCallbackFunction::create([safe, onOk](int answer) { if (safe != nullptr && answer == 1) onOk(); }));
    };
    const auto video = links.videos[(size_t) chosenVideo];

    // 1. El aviso de derechos y términos de uso, una vez por emisora.
    if (step <= 0 && !downloader->isAcknowledged()) {
        ask(juce::AlertWindow::WarningIcon, TRANS("online_download_notice_title"), TRANS("online_download_notice"),
            TRANS("online_download_notice_ok"), [safe] { safe->downloader->acknowledge(); safe->confirmDownload(1); });
        return;
    }
    // 2. Las herramientas, si faltan: se instalan y la canción espera su turno.
    if (step <= 1) {
        const auto missing = downloader->getMissingTools();
        if (!missing.empty() && !downloader->getStatus().installing) {
            juce::StringArray names;
            for (const auto& a : missing) names.add(a.name);
            ask(juce::AlertWindow::QuestionIcon, TRANS("online_tools_title"),
                TRANS("online_tools_text").replace("%1", names.joinIntoString(", "))
                                          .replace("%2", juce::String(DownloadTools::totalMegabytes(missing)))
                                          .replace("%3", DownloadTools::defaultFolder().getFullPathName()),
                TRANS("online_tools_install"), [safe] { safe->downloader->installTools(); safe->confirmDownload(2); });
            return;
        }
    }
    // 3. Ya la tiene la emisora.
    const int owned = ownedAt(detailRow);
    if (step <= 2 && owned >= 0) {
        ask(juce::AlertWindow::QuestionIcon, TRANS("online_download_owned_title"), TRANS("online_download_owned"),
            TRANS("online_download_btn"), [safe] { safe->confirmDownload(3); });
        return;
    }
    // 4. El video no es seguro que sea esa grabación.
    if (step <= 3 && video.score < SongSearch::possibleMatch) {
        ask(juce::AlertWindow::QuestionIcon, TRANS("online_download_doubtful_title"), TRANS("online_download_doubtful"),
            TRANS("online_download_btn"), [safe] { safe->confirmDownload(4); });
        return;
    }

    if (downloader->enqueue(links.track, video) == 0)
        flash(TRANS("online_download_already"), ThemeManager::getInstance().getWarningColour());
    refreshDownloads();
}

juce::String OnlineSearchView::problemText(SongDownload::Problem problem, const juce::String& detail) const {
    using P = SongDownload::Problem;
    switch (problem) {
        case P::RateLimited:   return TRANS("online_problem_rate_limited");
        case P::BotCheck:      return TRANS("online_problem_bot_check");
        case P::Unavailable:
        case P::LoginRequired:  // lo de las redes (enlaces de Temporales) no llega aquí
        case P::NoAudio:
        case P::Unsupported:
        case P::Live:          return TRANS("online_problem_unavailable");
        case P::AgeRestricted: return TRANS("online_problem_age");
        case P::Region:        return TRANS("online_problem_region");
        case P::Network:       return TRANS("online_problem_network");
        case P::Tools:         return TRANS("online_problem_tools");
        case P::NoMatch:       return TRANS("online_problem_no_match");
        case P::Other:
            return detail == "import" ? TRANS("online_problem_import")
                                      : TRANS("online_problem_other").replace("%1", detail.substring(0, 140));
        case P::None: break;
    }
    return {};
}

juce::String OnlineSearchView::jobChip(const SongDownloader::Job& job, juce::Colour& colour) const {
    auto& t = ThemeManager::getInstance();
    switch (job.state) {
        case SongDownloader::State::Queued:
            colour = t.getSecondaryTextColour();
            return TRANS("online_chip_queued");
        case SongDownloader::State::Downloading:
            colour = t.getHighlightColour();
            if (job.video.id.isEmpty()) return TRANS("online_chip_searching");
            return job.progress >= 0.999 ? TRANS("online_chip_converting")
                                         : TRANS("online_chip_downloading").replace("%1", juce::String(juce::roundToInt(job.progress * 100)));
        case SongDownloader::State::Importing:
            colour = t.getHighlightColour();
            return TRANS("online_chip_importing");
        case SongDownloader::State::Done:
            colour = t.getSuccessColour();
            return TRANS("online_chip_done");
        case SongDownloader::State::Duplicate:
            colour = t.getSuccessColour();
            return TRANS("online_search_owned_chip");
        case SongDownloader::State::Failed:
            colour = t.getErrorColour();
            return job.problem == SongDownload::Problem::NoMatch ? TRANS("online_chip_no_match") : TRANS("online_chip_failed");
        case SongDownloader::State::Cancelled:
            break;
    }
    return {};
}

void OnlineSearchView::refreshDownloads() {
    if (downloader == nullptr) return;
    auto& t = ThemeManager::getInstance();
    const auto s = downloader->getStatus();
    const auto jobs = downloader->getJobs(SongDownloader::Kind::Song);  // los enlaces de Temporales tienen su pestaña
    const auto now = juce::Time::getCurrentTime();

    // Una lista de YouTube que esperaba a que se instalaran las herramientas.
    if (pendingLink.has_value() && !s.installing) {
        const auto link = *pendingLink;
        pendingLink.reset();
        if (s.toolsReady) {
            openLink(link);
            return;
        }
    }

    const SongDownloader::Job* active = nullptr;
    const SongDownloader::Job* lastFailed = nullptr;
    int done = 0, failed = 0, duplicates = 0;
    for (const auto& j : jobs) {
        if (j.id == s.activeJob) active = &j;
        if (j.state == SongDownloader::State::Done) ++done;
        if (j.state == SongDownloader::State::Duplicate) ++duplicates;
        if (j.state == SongDownloader::State::Failed) { ++failed; lastFailed = &j; }
    }
    const auto queued = s.queued > 0 ? dot() + TRANS("online_download_queued").replace("%1", juce::String(s.queued)) : juce::String();

    juce::String text, action;
    std::function<void()> act;
    auto colour = t.getSecondaryTextColour();
    bool bar = false;
    double progress = 0.0;

    if (s.installing) {
        text = TRANS("online_tools_installing").replace("%1", s.installStep);
        if (s.installProgress >= 0.0) text << "  " << juce::roundToInt(s.installProgress * 100) << " %";
        bar = true;
        progress = s.installProgress;
        colour = t.getHighlightColour();
    } else if (s.installError.isNotEmpty()) {
        text = TRANS("online_tools_failed").replace("%1", s.installErrorStep).replace("%2", TRANS("online_tools_error_" + s.installError));
        colour = t.getErrorColour();
        action = TRANS("online_tools_retry");
        act = [this] { downloader->installTools(); };
    } else if (active != nullptr) {
        const auto title = "\"" + TrackNaming::display(active->track.title) + "\"";
        if (active->state == SongDownloader::State::Importing)
            text = TRANS("online_download_status_importing").replace("%1", title);
        else if (active->video.id.isEmpty())
            text = TRANS("online_download_status_searching").replace("%1", title);
        else if (active->progress >= 0.999)
            text = TRANS("online_download_status_converting").replace("%1", title);
        else
            text = TRANS("online_download_status_downloading").replace("%1", title)
                                                              .replace("%2", juce::String(juce::roundToInt(active->progress * 100)));
        // De un álbum o una playlist: cuál es de cuántas.
        if (active->groupId > 0)
            if (const auto group = downloader->getGroup(active->groupId); group.has_value()) {
                int total = 0, position = 0;
                for (const auto& j : jobs) {
                    if (j.groupId != active->groupId || j.state == SongDownloader::State::Cancelled) continue;
                    ++total;
                    if (j.id == active->id) position = total;
                }
                text = TRANS("online_download_group").replace("%1", group->name).replace("%2", juce::String(position))
                                                     .replace("%3", juce::String(total)) + dot() + text;
            }
        text << queued;
        bar = true;
        progress = active->state == SongDownloader::State::Downloading && active->progress < 0.999 && active->video.id.isNotEmpty()
                 ? active->progress : -1.0;
        colour = t.getPrimaryTextColour();
        if (active->state == SongDownloader::State::Downloading) {
            action = TRANS("online_download_cancel_short");
            act = [this, id = active->id] { downloader->cancel(id); };
        }
    } else if (s.pausedUntil > now) {
        text = TRANS(s.pauseReason == SongDownload::Problem::BotCheck ? "online_download_paused_bot" : "online_download_paused")
                   .replace("%1", s.pausedUntil.formatted("%H:%M")) + queued;
        colour = t.getWarningColour();
    } else if (s.queued > 0) {
        const int seconds = s.nextStart > now ? (int) std::ceil((s.nextStart - now).inSeconds()) : 0;
        text = seconds > 0 ? TRANS("online_download_next").replace("%1", UiStyle::formatTime(seconds)) + queued
                           : TRANS("online_download_starting") + queued;
    } else if (done + failed + duplicates > 0) {
        juce::StringArray parts;
        if (done > 0) parts.add(TRANS("online_download_done_count").replace("%1", juce::String(done)));
        if (duplicates > 0) parts.add(TRANS("online_download_duplicate_count").replace("%1", juce::String(duplicates)));
        if (failed > 0) parts.add(TRANS("online_download_failed_count").replace("%1", juce::String(failed)));
        text = parts.joinIntoString(dot());
        if (lastFailed != nullptr) text << ". " << problemText(lastFailed->problem, lastFailed->detail);
        colour = failed > 0 ? t.getWarningColour() : t.getSuccessColour();
        if (done > 0) {
            action = TRANS("online_download_review_short");
            act = [this] { if (onOpenReview) onOpenReview(); };
        }
    }

    const bool layoutChanged = bar != downloadBar.isVisible() || action.isNotEmpty() != downloadActionButton.isVisible()
                            || action != downloadActionButton.getButtonText();
    downloadText = text;
    downloadColour = colour;
    downloadProgress = progress;
    downloadBar.setVisible(bar);
    downloadActionButton.setVisible(action.isNotEmpty());
    downloadActionButton.setButtonText(action);
    downloadAction = act;
    table.repaint();
    if (layoutChanged) resized();
    refreshListBar();
    refreshButtons();
}

bool OnlineSearchView::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress('c', juce::ModifierKeys::commandModifier, 0)) {
        copyLink();
        return true;
    }
    // En una lista, la barra espaciadora marca o desmarca las elegidas.
    if (page == Page::List && key == juce::KeyPress::spaceKey) {
        const auto selected = table.getSelectedRows();
        for (int i = 0; i < selected.size(); ++i) toggleChecked(selected[i]);
        return selected.size() > 0;
    }
    if (page == Page::List && key == juce::KeyPress(juce::KeyPress::leftKey, juce::ModifierKeys::altModifier, 0)) {
        closeList();
        return true;
    }
    return false;
}

//==============================================================================
// Textos

juce::String OnlineSearchView::errorText(const juce::String& code) const {
    if (code == "offline") return TRANS("online_search_offline");
    if (code == "youtube_wait") return TRANS("online_search_youtube_wait");
    if (code == "tools") return TRANS("online_list_error_tools");
    if (code == "empty") return TRANS("online_list_error_empty");
    if (code == "private") return TRANS("online_list_error_private");
    if (code == "unavailable" || code == "no data" || code == "http 404") return TRANS("online_list_error_unavailable");
    return code;
}

juce::String OnlineSearchView::statusText() const {
    if (page == Page::Albums) {
        if (albumResults.working) return TRANS("online_album_status_working");
        if (albumResults.generation == 0 || albumResults.error.isNotEmpty()) return {};
        const int n = (int) albumResults.albums.size();
        return n == 1 ? TRANS("online_album_status_one") : TRANS("online_album_status_count").replace("%1", juce::String(n));
    }
    if (page == Page::List) return {};
    if (results.working) return TRANS("online_search_status_working");
    if (results.generation == 0 || results.error.isNotEmpty()) return {};
    const int n = (int) results.tracks.size();
    return n == 1 ? TRANS("online_search_status_one") : TRANS("online_search_status_count").replace("%1", juce::String(n));
}

juce::String OnlineSearchView::matchLabel(double score) const {
    return TRANS(score >= SongSearch::goodMatch ? "online_search_match_good"
               : score >= SongSearch::possibleMatch ? "online_search_match_possible" : "online_search_match_doubtful");
}

juce::Colour OnlineSearchView::matchColour(double score) const {
    auto& t = ThemeManager::getInstance();
    return score >= SongSearch::goodMatch ? t.getSuccessColour()
         : score >= SongSearch::possibleMatch ? t.getWarningColour() : t.getMutedTextColour();
}

juce::String OnlineSearchView::kindLabel(const SongSearch::Video& video) const {
    switch (video.kind) {
        case SongSearch::Video::Kind::OfficialAudio: return TRANS("online_search_kind_audio");
        case SongSearch::Video::Kind::OfficialVideo: return TRANS("online_search_kind_video");
        case SongSearch::Video::Kind::UserUpload:    return TRANS("online_search_kind_user");
        default: return video.fromMusic ? juce::String() : video.channel;
    }
}

juce::String OnlineSearchView::recordTypeLabel(const juce::String& type) const {
    if (type == "single") return TRANS("online_album_type_single");
    if (type == "ep") return TRANS("online_album_type_ep");
    if (type == "compile") return TRANS("online_album_type_compile");
    return TRANS("online_album_type_album");
}

//==============================================================================
// Tabla

int OnlineSearchView::getNumRows() {
    switch (page) {
        case Page::Songs:  return (int) results.tracks.size();
        case Page::Albums: return (int) albumResults.albums.size();
        case Page::List:   return (int) list.items.size();
    }
    return 0;
}

void OnlineSearchView::paintRowBackground(juce::Graphics& g, int rowNumber, int, int height, bool rowIsSelected) {
    auto& t = ThemeManager::getInstance();
    if (rowIsSelected) {
        g.fillAll(t.getSelectionColour());
        g.setColour(t.getHighlightColour());
        g.fillRect(0, 0, 3, height);
    } else if (rowNumber % 2) {
        g.fillAll(t.getPrimaryTextColour().withAlpha(0.025f));
    }
}

void OnlineSearchView::paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool) {
    if (rowNumber < 0 || rowNumber >= getNumRows()) return;
    auto& t = ThemeManager::getInstance();
    const auto area = juce::Rectangle<int>(width, height).reduced(8, 0);
    auto chip = [&g, &area](juce::String text, juce::Colour colour) {
        if (text.isEmpty()) return;
        text = UiStyle::toUpper(text);
        const float w = juce::jmin((float) area.getWidth(), UiStyle::getChipWidth(text, 22.0f));
        UiStyle::drawChip(g, area.toFloat().removeFromLeft(w).withSizeKeepingCentre(w, 22.0f), text, colour.withAlpha(0.16f), colour);
    };

    if (page == Page::Albums) {
        const auto& album = albumResults.albums[(size_t) rowNumber];
        switch (columnId) {
            case colAlbumName:
                g.setColour(t.getPrimaryTextColour());
                g.setFont(UiStyle::ui(14.0f));
                g.drawText(album.title, area, juce::Justification::centredLeft, true);
                break;
            case colAlbumArtist:
                g.setColour(t.getSecondaryTextColour());
                g.setFont(UiStyle::ui(13.5f));
                g.drawText(TrackNaming::display(album.artist), area, juce::Justification::centredLeft, true);
                break;
            case colAlbumType:
                g.setColour(t.getMutedTextColour());
                g.setFont(UiStyle::ui(13.0f));
                g.drawText(recordTypeLabel(album.recordType), area, juce::Justification::centredLeft, true);
                break;
            case colAlbumTracks:
                g.setColour(t.getSecondaryTextColour());
                g.setFont(UiStyle::mono(12.5f));
                g.drawText(album.tracks > 0 ? juce::String(album.tracks) : juce::String("-"), area, juce::Justification::centredRight, false);
                break;
            default: break;
        }
        return;
    }

    if (page == Page::List) {
        const auto& item = list.items[(size_t) rowNumber];
        const bool enabled = canCheck(rowNumber);
        const auto dim = [enabled](juce::Colour c) { return enabled ? c : c.withMultipliedAlpha(0.5f); };
        switch (columnId) {
            case colCheck: {
                const auto box = juce::Rectangle<float>((float) width, (float) height).withSizeKeepingCentre(18.0f, 18.0f);
                getLookAndFeel().drawTickBox(g, table, box.getX(), box.getY(), box.getWidth(), box.getHeight(),
                                             isChecked(rowNumber), enabled, false, false);
                break;
            }
            case colNumber:
                g.setColour(dim(t.getMutedTextColour()));
                g.setFont(UiStyle::mono(12.0f));
                g.drawText(juce::String(item.track.position > 0 ? item.track.position : rowNumber + 1), area,
                           juce::Justification::centredRight, false);
                break;
            case colItemTitle:
                g.setColour(dim(t.getPrimaryTextColour()));
                g.setFont(UiStyle::ui(14.0f));
                g.drawText(TrackNaming::display(item.track.title), area, juce::Justification::centredLeft, true);
                break;
            case colItemArtist:
                g.setColour(dim(t.getSecondaryTextColour()));
                g.setFont(UiStyle::ui(13.5f));
                g.drawText(TrackNaming::display(item.track.artist), area, juce::Justification::centredLeft, true);
                break;
            case colItemLength:
                g.setColour(dim(t.getSecondaryTextColour()));
                g.setFont(UiStyle::mono(12.5f));
                g.drawText(item.track.duration > 0 ? UiStyle::formatTime(item.track.duration) : juce::String("-"), area,
                           juce::Justification::centredRight, false);
                break;
            case colItemState: {
                juce::Colour colour;
                const auto text = itemChip(rowNumber, colour);
                chip(text, colour);
                break;
            }
            default: break;
        }
        return;
    }

    const auto& track = results.tracks[(size_t) rowNumber];
    switch (columnId) {
        case colTitle:
            g.setColour(t.getPrimaryTextColour());
            g.setFont(UiStyle::ui(14.0f));
            g.drawText(TrackNaming::display(track.title), area, juce::Justification::centredLeft, true);
            break;
        case colArtist:
            g.setColour(t.getSecondaryTextColour());
            g.setFont(UiStyle::ui(13.5f));
            g.drawText(TrackNaming::display(track.artist), area, juce::Justification::centredLeft, true);
            break;
        case colAlbum:
            g.setColour(t.getMutedTextColour());
            g.setFont(UiStyle::ui(13.0f));
            g.drawText(track.album, area, juce::Justification::centredLeft, true);
            break;
        case colLength:
            g.setColour(t.getSecondaryTextColour());
            g.setFont(UiStyle::mono(12.5f));
            g.drawText(track.duration > 0 ? UiStyle::formatTime(track.duration) : juce::String("-"), area,
                       juce::Justification::centredRight, false);
            break;
        case colOwned: {
            // Cómo va su descarga; si no se está bajando, si ya está en la biblioteca.
            juce::String text;
            auto colour = t.getSuccessColour();
            if (downloader != nullptr)
                if (const auto job = downloader->jobForTrack(track.id); job.has_value())
                    text = jobChip(*job, colour);
            if (text.isEmpty() && rowNumber < (int) ownedIds.size() && ownedIds[(size_t) rowNumber] >= 0) {
                text = TRANS("online_search_owned_chip");
                colour = t.getSuccessColour();
            }
            chip(text, colour);
            break;
        }
        default: break;
    }
}

void OnlineSearchView::selectedRowsChanged(int lastRowSelected) {
    showDetail(lastRowSelected);
}

void OnlineSearchView::returnKeyPressed(int lastRowSelected) {
    if (page == Page::Albums) openAlbum(lastRowSelected);
    else if (page == Page::List) toggleChecked(lastRowSelected);
    else copyLink();
}

void OnlineSearchView::cellClicked(int rowNumber, int columnId, const juce::MouseEvent&) {
    if (page == Page::List && columnId == colCheck) toggleChecked(rowNumber);
}

void OnlineSearchView::cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent&) {
    if (page == Page::Albums) openAlbum(rowNumber);
    else if (page == Page::List && columnId != colCheck) toggleChecked(rowNumber);
}

//==============================================================================
// Lista de videos

int OnlineSearchView::VideoModel::getNumRows() {
    return owner.hasLinks ? (int) owner.links.videos.size() : 0;
}

void OnlineSearchView::VideoModel::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
    if (row < 0 || row >= getNumRows()) return;
    auto& t = ThemeManager::getInstance();
    const auto& v = owner.links.videos[(size_t) row];

    if (selected) {
        g.fillAll(t.getSelectionColour());
        g.setColour(t.getHighlightColour());
        g.fillRect(0, 0, 3, height);
    }
    g.setColour(t.getOutlineColour());
    g.fillRect(0, height - 1, width, 1);

    auto area = juce::Rectangle<int>(width, height).reduced(10, 6);

    // A la derecha: qué tanto coincide y de dónde viene. Un video de una lista de YouTube lo
    // eligió quien armó la lista: no se compara.
    auto right = area.removeFromRight(100);
    area.removeFromRight(8);
    if (!owner.isYouTubeItem(owner.detailRow)) {
        const auto label = UiStyle::toUpper(owner.matchLabel(v.score));
        const auto colour = owner.matchColour(v.score);
        const float w = juce::jmin((float) right.getWidth(), UiStyle::getChipWidth(label, 20.0f, true));
        UiStyle::drawChip(g, right.removeFromTop(20).toFloat().removeFromRight(w), label, colour.withAlpha(0.16f), colour, true);
    } else {
        right.removeFromTop(20);
    }
    g.setColour(t.getMutedTextColour());
    g.setFont(UiStyle::caption(10.5f));
    g.drawText(UiStyle::toUpper(TRANS(v.fromMusic ? "online_search_source_music" : "online_search_source_web")),
               right.withTrimmedTop(4), juce::Justification::centredRight, true);

    g.setColour(t.getPrimaryTextColour());
    g.setFont(selected ? UiStyle::semibold(13.5f) : UiStyle::ui(13.5f));
    g.drawText(v.title, area.removeFromTop(20), juce::Justification::centredLeft, true);

    juce::StringArray parts;
    if (v.artists.isNotEmpty()) parts.add(v.artists);
    if (v.duration > 0) parts.add(UiStyle::formatTime(v.duration));
    if (const auto kind = owner.kindLabel(v); kind.isNotEmpty() && kind != v.artists) parts.add(kind);
    g.setColour(t.getSecondaryTextColour());
    g.setFont(UiStyle::ui(12.5f));
    g.drawText(parts.joinIntoString(dot()), area.withTrimmedTop(2), juce::Justification::centredLeft, true);
}

void OnlineSearchView::VideoModel::selectedRowsChanged(int lastRowSelected) {
    owner.chooseVideo(lastRowSelected);
}

void OnlineSearchView::VideoModel::listBoxItemDoubleClicked(int row, const juce::MouseEvent&) {
    if (owner.hasLinks && row >= 0 && row < (int) owner.links.videos.size())
        External::openUrl(SongSearch::youTubeUrl(owner.links.videos[(size_t) row].id));
}

//==============================================================================
// Dibujo y medidas

void OnlineSearchView::paint(juce::Graphics& g) {
    auto& t = ThemeManager::getInstance();
    g.fillAll(t.getBaseBackgroundColour());

    // Estado de la búsqueda, a la derecha del campo.
    const bool working = page == Page::Albums ? albumResults.working : results.working;
    g.setColour(working ? t.getHighlightColour() : t.getMutedTextColour());
    g.setFont(UiStyle::ui(13.0f));
    g.drawText(statusText(), statusArea, juce::Justification::centredRight, true);

    // La cabecera de la lista abierta: carátula, título, de quién es y cómo va.
    if (page == Page::List) {
        drawCover(g, searcher.getCover(list.coverUrl), listCoverArea.toFloat(), 6.0f,
                  list.source == SongSearcher::List::Source::DeezerAlbum ? "music" : "list");
        auto info = listInfoArea;
        g.setColour(t.getPrimaryTextColour());
        g.setFont(UiStyle::semibold(16.0f));
        g.drawText(list.title.isNotEmpty() ? list.title : TRANS("online_list_loading"), info.removeFromTop(22),
                   juce::Justification::centredLeft, true);
        juce::StringArray parts;
        if (list.owner.isNotEmpty()) parts.add(TrackNaming::display(list.owner));
        if (list.year > 0) parts.add(juce::String(list.year));
        if (list.total > 0) parts.add(TRANS(list.total == 1 ? "online_list_songs_one" : "online_list_songs").replace("%1", juce::String(list.total)));
        g.setColour(t.getSecondaryTextColour());
        g.setFont(UiStyle::ui(13.0f));
        g.drawText(parts.joinIntoString(dot()), info.removeFromTop(19), juce::Justification::centredLeft, true);
        const auto status = listStatusText();
        g.setColour(list.state == SongSearcher::List::State::Error || list.error == "youtube_wait" ? t.getWarningColour()
                    : list.state == SongSearcher::List::State::Done ? t.getMutedTextColour() : t.getHighlightColour());
        g.setFont(UiStyle::ui(12.5f));
        g.drawText(status, info.removeFromTop(18), juce::Justification::centredLeft, true);

        g.setColour(t.getSecondaryTextColour());
        g.setFont(UiStyle::ui(13.0f));
        g.drawFittedText(listSummaryText(), listSummaryArea, juce::Justification::centredLeft, 2, 0.85f);
    }

    // Detalle de la canción (o del álbum) elegida.
    UiStyle::drawPanel(g, detailArea.toFloat());
    if (page == Page::Albums) {
        if (detailRow < 0 || detailRow >= (int) albumResults.albums.size()) {
            UiStyle::drawEmptyState(g, detailArea, "music", TRANS("online_album_pick"), {});
        } else {
            const auto& album = albumResults.albums[(size_t) detailRow];
            drawCover(g, searcher.getCover(album.coverUrl), coverArea.toFloat(), 8.0f, "music");
            auto info = infoArea;
            const auto titleFont = UiStyle::semibold(17.0f);
            const bool oneLine = juce::GlyphArrangement::getStringWidth(titleFont, album.title) <= (float) info.getWidth();
            g.setColour(t.getPrimaryTextColour());
            g.setFont(titleFont);
            g.drawFittedText(album.title, info.removeFromTop(oneLine ? 26 : 44), juce::Justification::topLeft, 2, 0.9f);
            g.setColour(t.getSecondaryTextColour());
            g.setFont(UiStyle::ui(14.0f));
            g.drawText(TrackNaming::display(album.artist), info.removeFromTop(20), juce::Justification::centredLeft, true);
            g.setColour(t.getMutedTextColour());
            g.setFont(UiStyle::ui(13.0f));
            juce::String line = recordTypeLabel(album.recordType);
            if (album.tracks > 0) line << dot() << TRANS(album.tracks == 1 ? "online_list_songs_one" : "online_list_songs").replace("%1", juce::String(album.tracks));
            g.drawText(line, info.removeFromTop(20), juce::Justification::centredLeft, true);
            UiStyle::drawEmptyState(g, videoMessageArea, "list", TRANS("online_album_hint_title"), TRANS("online_album_hint"));
        }
    } else if (!hasLinks) {
        UiStyle::drawEmptyState(g, detailArea, "music", TRANS("online_search_pick"), {});
    } else {
        const auto& track = links.track;

        // Carátula (o un recuadro con una nota mientras llega).
        drawCover(g, links.cover, coverArea.toFloat(), 8.0f, "music");

        // El título ocupa dos líneas solo si no cabe en una.
        auto info = infoArea;
        const auto titleFont = UiStyle::semibold(17.0f);
        const auto title = TrackNaming::display(track.title);
        const bool oneLine = juce::GlyphArrangement::getStringWidth(titleFont, title) <= (float) info.getWidth();
        g.setColour(t.getPrimaryTextColour());
        g.setFont(titleFont);
        g.drawFittedText(title, info.removeFromTop(oneLine ? 26 : 44), juce::Justification::topLeft, 2, 0.9f);
        g.setColour(t.getSecondaryTextColour());
        g.setFont(UiStyle::ui(14.0f));
        g.drawText(TrackNaming::display(TrackNaming::creditLine(track.artist, track.featured)), info.removeFromTop(20),
                   juce::Justification::centredLeft, true);
        g.setColour(t.getMutedTextColour());
        g.setFont(UiStyle::ui(13.0f));
        g.drawText(track.album + (track.year > 0 ? dot() + juce::String(track.year) : juce::String()), info.removeFromTop(20),
                   juce::Justification::centredLeft, true);
        juce::String numbers = track.duration > 0 ? UiStyle::formatTime(track.duration) : juce::String();
        if (track.isrc.isNotEmpty()) numbers << (numbers.isNotEmpty() ? dot() : juce::String()) << TRANS("online_search_isrc").replace("%1", track.isrc);
        g.setFont(UiStyle::mono(12.0f));
        g.drawText(numbers, info.removeFromTop(20), juce::Justification::centredLeft, true);

        // ¿Ya la tiene la emisora?
        const int owned = ownedAt(detailRow);
        auto ownedRow = ownedArea.toFloat();
        if (owned >= 0) {
            const auto text = UiStyle::toUpper(TRANS("online_search_owned"));
            const float w = UiStyle::getChipWidth(text, 22.0f, true);
            UiStyle::drawChip(g, ownedRow.removeFromLeft(w).withSizeKeepingCentre(w, 22.0f), text,
                              t.getSuccessColour().withAlpha(0.16f), t.getSuccessColour(), true);
            ownedRow.removeFromLeft(8.0f);
            juce::String name;
            for (const auto& row : libraryKeys)
                if (row.id == owned) name = TrackNaming::display(str(row.artist)) + juce::String::fromUTF8(" \xe2\x80\x93 ") + TrackNaming::display(str(row.title));
            g.setColour(t.getSecondaryTextColour());
            g.setFont(UiStyle::ui(13.0f));
            g.drawText(name, ownedRow.toNearestInt(), juce::Justification::centredLeft, true);
        } else {
            g.setColour(t.getMutedTextColour());
            g.setFont(UiStyle::ui(13.0f));
            g.drawText(TRANS("online_search_not_owned"), ownedRow.toNearestInt(), juce::Justification::centredLeft, true);
        }

        UiStyle::drawSectionTitle(g, videosCaptionArea, TRANS(isYouTubeItem(detailRow) ? "online_list_video" : "online_search_links"));
    }

    // Pie: lo último que pasó o de dónde salen los datos.
    // Si hay descargas, cómo va la fila.
    const bool showFlash = footerMessage.isNotEmpty() && juce::Time::getMillisecondCounter() < footerUntil;
    g.setColour(showFlash ? footerColour : downloadText.isNotEmpty() ? downloadColour : t.getMutedTextColour());
    g.setFont(UiStyle::ui(13.0f));
    g.drawFittedText(showFlash ? footerMessage : downloadText.isNotEmpty() ? downloadText : TRANS("online_search_footer"),
                     footerArea, juce::Justification::centredLeft, 2, 0.85f);
}

void OnlineSearchView::paintOverChildren(juce::Graphics& g) {
    auto& t = ThemeManager::getInstance();
    UiStyle::drawIcon(g, "search", searchBox.getBounds().toFloat().removeFromLeft(34.0f).withSizeKeepingCentre(15.0f, 15.0f),
                      t.getMutedTextColour());

    // La tabla vacía dice por qué.
    const auto area = tableArea.withTrimmedTop(table.getHeaderHeight());
    if (page == Page::Songs && results.tracks.empty()) {
        if (results.working)
            UiStyle::drawEmptyState(g, area, "search", TRANS("online_search_status_working"), "\"" + searchBox.getText().trim() + "\"");
        else if (results.error.isNotEmpty())
            UiStyle::drawEmptyState(g, area, "globe", TRANS("online_search_error").replace("%1", errorText(results.error)), {});
        else if (results.generation > 0)
            UiStyle::drawEmptyState(g, area, "search", TRANS("online_search_no_results"), TRANS("online_search_no_results_hint"));
        else
            UiStyle::drawEmptyState(g, area, "globe", TRANS("online_search_empty_title"), TRANS("online_search_empty_hint"));
    } else if (page == Page::Albums && albumResults.albums.empty()) {
        if (albumResults.working)
            UiStyle::drawEmptyState(g, area, "search", TRANS("online_album_status_working"), "\"" + searchBox.getText().trim() + "\"");
        else if (albumResults.error.isNotEmpty())
            UiStyle::drawEmptyState(g, area, "globe", TRANS("online_search_error").replace("%1", errorText(albumResults.error)), {});
        else if (albumResults.generation > 0)
            UiStyle::drawEmptyState(g, area, "search", TRANS("online_album_no_results"), TRANS("online_search_no_results_hint"));
        else
            UiStyle::drawEmptyState(g, area, "globe", TRANS("online_album_empty_title"), TRANS("online_album_empty_hint"));
    } else if (page == Page::List && list.items.empty()) {
        if (list.state == SongSearcher::List::State::Error)
            UiStyle::drawEmptyState(g, area, "globe", TRANS("online_list_error").replace("%1", errorText(list.error)), {});
        else
            UiStyle::drawEmptyState(g, area, "search", TRANS("online_list_loading"),
                                    list.source == SongSearcher::List::Source::YouTube ? TRANS("online_list_loading_youtube") : juce::String());
    }

    // La lista de videos vacía: buscando, error o nada.
    if (page != Page::Albums && hasLinks && links.videos.empty()) {
        const bool pending = links.state == SongSearcher::Links::State::Pending;
        const auto title = pending ? TRANS("online_search_links_working")
                         : links.error.isNotEmpty() ? errorText(links.error) : TRANS("online_search_links_none");
        UiStyle::drawEmptyState(g, videoMessageArea, pending ? "search" : "globe", title,
                                pending ? juce::String() : TRANS("online_search_links_none_hint"));
    }
}

void OnlineSearchView::resized() {
    auto area = getLocalBounds().reduced(padding);

    auto top = area.removeFromTop(UiStyle::controlHeight + 2);
    modeArea = top.removeFromLeft(juce::jmax(songsModeButton.getBestWidthForHeight(top.getHeight()),
                                             albumsModeButton.getBestWidthForHeight(top.getHeight())) * 2 + 24);
    songsModeButton.setBounds(modeArea.withWidth(modeArea.getWidth() / 2));
    albumsModeButton.setBounds(modeArea.withTrimmedLeft(modeArea.getWidth() / 2));
    top.removeFromLeft(10);
    searchBox.setBounds(top.removeFromLeft(juce::jmin(520, top.getWidth() - 260)));
    top.removeFromLeft(10);
    searchButton.setBounds(top.removeFromLeft(searchButton.getBestWidthForHeight(top.getHeight()) + 30));
    top.removeFromLeft(12);
    statusArea = top;
    area.removeFromTop(12);

    auto footer = area.removeFromBottom(38);
    area.removeFromBottom(10);
    closeButton.setBounds(footer.removeFromRight(closeButton.getBestWidthForHeight(38) + 26));
    footer.removeFromRight(12);
    if (downloadActionButton.isVisible()) {
        downloadActionButton.setBounds(footer.removeFromRight(downloadActionButton.getBestWidthForHeight(34) + 30).withSizeKeepingCentre(
            downloadActionButton.getBestWidthForHeight(34) + 30, 34));
        footer.removeFromRight(10);
    }
    if (downloadBar.isVisible()) {
        downloadBar.setBounds(footer.removeFromRight(juce::jmin(180, footer.getWidth() / 4)).withSizeKeepingCentre(juce::jmin(180, footer.getWidth() / 4), 10));
        footer.removeFromRight(12);
    }
    footerArea = footer;

    detailArea = area.removeFromRight(juce::jmin(detailWidth, area.getWidth() * 45 / 100));
    area.removeFromRight(12);

    // Una lista: arriba su cabecera (con "Volver") y abajo las casillas y "Descargar".
    listHeaderArea = listSummaryArea = listCoverArea = listInfoArea = {};
    if (page == Page::List) {
        listHeaderArea = area.removeFromTop(listHeaderHeight);
        auto header = listHeaderArea;
        backButton.setBounds(header.removeFromLeft(backButton.getBestWidthForHeight(32) + 30).withSizeKeepingCentre(
            backButton.getBestWidthForHeight(32) + 30, 32));
        header.removeFromLeft(12);
        listCoverArea = header.removeFromLeft(listCoverSize).withSizeKeepingCentre(listCoverSize, listCoverSize);
        header.removeFromLeft(12);
        listInfoArea = header.withSizeKeepingCentre(header.getWidth(), 59);
        area.removeFromTop(8);

        auto bar = area.removeFromBottom(listBarHeight);
        area.removeFromBottom(8);
        const int h = 32;
        auto fit = [h](juce::TextButton& b) { return b.getBestWidthForHeight(h) + 24; };
        checkAllButton.setBounds(bar.removeFromLeft(fit(checkAllButton)).withSizeKeepingCentre(fit(checkAllButton), h));
        bar.removeFromLeft(4);
        checkNoneButton.setBounds(bar.removeFromLeft(fit(checkNoneButton)).withSizeKeepingCentre(fit(checkNoneButton), h));
        bar.removeFromLeft(12);
        if (listDownloadButton.isVisible()) {
            const int w = fit(listDownloadButton) + 10;
            listDownloadButton.setBounds(bar.removeFromRight(w).withSizeKeepingCentre(w, UiStyle::controlHeight));
            bar.removeFromRight(8);
        }
        if (listCancelButton.isVisible()) {
            listCancelButton.setBounds(bar.removeFromRight(fit(listCancelButton)).withSizeKeepingCentre(fit(listCancelButton), h));
            bar.removeFromRight(8);
        }
        listSummaryArea = bar;
    }
    tableArea = area;
    table.setBounds(area);

    auto& header = table.getHeader();
    const int scroll = table.getViewport()->getScrollBarThickness();
    if (page == Page::Songs) {
        // En una ventana angosta el álbum no cabe (se ve en el detalle).
        const bool roomy = table.getWidth() >= 640;
        if (header.isColumnVisible(colAlbum) != roomy) header.setColumnVisible(colAlbum, roomy);
        const int flexible = juce::jmax(160, table.getWidth() - (70 + 120 + scroll));
        if (roomy) {
            header.setColumnWidth(colTitle, flexible * 40 / 100);
            header.setColumnWidth(colArtist, flexible * 30 / 100);
            header.setColumnWidth(colAlbum, flexible - flexible * 40 / 100 - flexible * 30 / 100);
        } else {
            header.setColumnWidth(colTitle, flexible * 55 / 100);
            header.setColumnWidth(colArtist, flexible - flexible * 55 / 100);
        }
    } else if (page == Page::Albums) {
        const int flexible = juce::jmax(160, table.getWidth() - (110 + 90 + scroll));
        header.setColumnWidth(colAlbumName, flexible * 55 / 100);
        header.setColumnWidth(colAlbumArtist, flexible - flexible * 55 / 100);
    } else {
        const int flexible = juce::jmax(160, table.getWidth() - (36 + 40 + 84 + 130 + scroll));
        header.setColumnWidth(colItemTitle, flexible * 58 / 100);
        header.setColumnWidth(colItemArtist, flexible - flexible * 58 / 100);
    }

    // Detalle: carátula y datos, si ya la tiene, los videos y las acciones abajo.
    auto d = detailArea.reduced(14);
    auto head = d.removeFromTop(coverSize);
    coverArea = head.removeFromLeft(coverSize);
    head.removeFromLeft(14);
    infoArea = head;
    d.removeFromTop(10);
    ownedArea = d.removeFromTop(24);
    d.removeFromTop(12);
    videosCaptionArea = d.removeFromTop(18);
    d.removeFromTop(6);

    // Abajo: el enlace a todo lo ancho, descargarlo o copiarlo, y abrirlo en cada servicio
    // (cada botón del ancho de su texto).
    const int h = UiStyle::controlHeight;
    auto columns = [h](juce::Rectangle<int> row, std::vector<juce::TextButton*> buttons, bool evenly) {
        std::vector<int> widths;
        int total = 0;
        for (auto* b : buttons) {
            widths.push_back(evenly ? 1 : b->getBestWidthForHeight(h) + 20);
            total += widths.back();
        }
        const int free = row.getWidth() - 8 * ((int) buttons.size() - 1);
        for (size_t i = 0; i < buttons.size(); ++i) {
            const int w = i + 1 == buttons.size() ? row.getWidth() : free * widths[i] / juce::jmax(1, total);
            buttons[i]->setBounds(row.removeFromLeft(w));
            row.removeFromLeft(8);
        }
    };
    if (page == Page::Albums) {
        columns(d.removeFromBottom(h), { &albumOpenButton, &albumDeezerButton }, false);
        d.removeFromBottom(10);
        videoList.setBounds(d);
        videoMessageArea = d;
        return;
    }
    columns(d.removeFromBottom(h), { &youTubeButton, &musicButton, &deezerButton, &spotifyButton }, false);
    d.removeFromBottom(6);
    if (downloadButton.isVisible()) columns(d.removeFromBottom(h), { &downloadButton, &copyButton }, true);
    else columns(d.removeFromBottom(h), { &copyButton }, true);
    d.removeFromBottom(8);
    linkField.setBounds(d.removeFromBottom(h));
    d.removeFromBottom(10);

    videoList.setBounds(d);
    videoMessageArea = d;
    searchYouTubeButton.setBounds(d.withSizeKeepingCentre(juce::jmin(d.getWidth(), searchYouTubeButton.getBestWidthForHeight(h) + 40), h)
                                   .translated(0, d.getHeight() / 2 - h - 6));
}

void OnlineSearchView::lookAndFeelChanged() {
    auto& t = ThemeManager::getInstance();
    songsModeButton.setButtonText(TRANS("online_mode_songs"));
    albumsModeButton.setButtonText(TRANS("online_mode_albums"));
    songsModeButton.setTooltip(TRANS("tip_online_mode_songs"));
    albumsModeButton.setTooltip(TRANS("tip_online_mode_albums"));
    searchBox.setFont(UiStyle::ui(14.5f));
    searchBox.setTextToShowWhenEmpty(TRANS(albumMode ? "online_album_placeholder" : "online_search_placeholder"), t.getMutedTextColour());
    searchButton.setButtonText(TRANS("online_search_btn"));
    linkField.setFont(UiStyle::mono(12.5f));
    linkField.applyFontToAllText(UiStyle::mono(12.5f));
    copyButton.setButtonText(TRANS("online_search_copy"));
    copyButton.setTooltip(TRANS("tip_online_copy"));
    downloadButton.setTooltip(TRANS("tip_online_download"));
    youTubeButton.setButtonText(TRANS("online_search_open_youtube"));
    youTubeButton.setTooltip(TRANS("tip_online_youtube"));
    musicButton.setButtonText(TRANS("online_search_open_music"));
    musicButton.setTooltip(TRANS("tip_online_music"));
    deezerButton.setButtonText(TRANS("online_search_open_deezer"));
    deezerButton.setTooltip(TRANS("tip_online_deezer"));
    spotifyButton.setButtonText(TRANS("online_search_spotify"));
    spotifyButton.setTooltip(TRANS("tip_online_spotify"));
    searchYouTubeButton.setButtonText(TRANS("online_search_search_youtube"));
    albumOpenButton.setButtonText(TRANS("online_album_open"));
    albumOpenButton.setTooltip(TRANS("tip_online_album_open"));
    albumDeezerButton.setButtonText(TRANS("online_search_open_deezer"));
    backButton.setButtonText(TRANS("online_list_back"));
    backButton.setTooltip(TRANS("tip_online_list_back"));
    checkAllButton.setButtonText(TRANS("online_list_check_all"));
    checkNoneButton.setButtonText(TRANS("online_list_check_none"));
    listCancelButton.setButtonText(TRANS("online_list_cancel"));
    listCancelButton.setTooltip(TRANS("tip_online_list_cancel"));
    listDownloadButton.setTooltip(TRANS("tip_online_list_download"));
    closeButton.setButtonText(TRANS("review_close"));

    configureColumns();
    table.setColour(juce::ListBox::backgroundColourId, t.getPanelBackgroundColour());
    videoList.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    refreshListBar();
    resized();
    repaint();
}

//==============================================================================

OnlineSearchWindow::OnlineSearchWindow(MusicLibrary& library, SongDownloader* downloader, const juce::String& query)
    : juce::DocumentWindow(TRANS("online_search_window_title"), ThemeManager::getInstance().getBaseBackgroundColour(),
                           juce::DocumentWindow::allButtons)
{
    setUsingNativeTitleBar(true);
    view = new OnlineSearchView(library, downloader);
    view->onCloseRequested = [this] { closeButtonPressed(); };
    view->onOpenReview = [this] { if (onOpenReview) onOpenReview(); };
    setContentOwned(view, false);
    setResizable(true, true);
    setResizeLimits(900, 560, 8000, 6000);

    // Que quepa en la pantalla (1366×768 incluida).
    const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const auto screen = display != nullptr ? display->userArea : juce::Rectangle<int>(0, 0, 1366, 768);
    centreWithSize(juce::jmin(1180, screen.getWidth() - 40), juce::jmin(740, screen.getHeight() - 40));
    setVisible(true);
    search(query);
}

void OnlineSearchWindow::search(const juce::String& query) {
    if (query.trim().isNotEmpty()) view->search(query);
    else view->grabKeyboardFocus();
}

void OnlineSearchWindow::closeButtonPressed() {
    if (onClosed) onClosed();
}
