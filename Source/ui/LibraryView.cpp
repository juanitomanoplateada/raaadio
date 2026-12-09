#include "LibraryView.h"
#include "TrackDetailsDialog.h"
#include "CartwallView.h"
#include "../audio/Deck.h"
#include "../autodj/OnAir.h"
#include "../library/Playlist.h"
#include "../helpers/ThemeManager.h"
#include "../helpers/UiStyle.h"

enum Columns { colTitle = 1, colArtist, colLength, colCategory };

LibraryView::LibraryView(MusicLibrary& lib)
    : library(lib), categorySidebar(lib)
{
    addAndMakeVisible(categorySidebar);
    addAndMakeVisible(refreshButton);
    addAndMakeVisible(searchBox);
    addAndMakeVisible(table);

    UiStyle::setVariant(refreshButton, "ghost");
    UiStyle::setIcon(refreshButton, "refresh");
    refreshButton.onClick = [this] { refresh(); };

    addAndMakeVisible(onlineButton);
    UiStyle::setVariant(onlineButton, "ghost");
    UiStyle::setIcon(onlineButton, "globe");
    addChildComponent(onlineEmptyButton);
    UiStyle::setVariant(onlineEmptyButton, "primary");
    UiStyle::setIcon(onlineEmptyButton, "globe");
    for (auto* b : { &onlineButton, &onlineEmptyButton })
        b->onClick = [this] { if (onSearchOnline) onSearchOnline(searchBox.getText().trim()); };

    searchBox.setIndents(34, 0);
    searchBox.setBorder({ 1, 1, 1, 30 });  // a la derecha, la X
    searchBox.setJustification(juce::Justification::centredLeft);
    searchBox.setFont(UiStyle::ui(14.5f));
    searchBox.onTextChange = [this] { refresh(); };
    searchBox.onEscapeKey = [this] { clearSearch(); };

    addChildComponent(clearSearchButton);  // después del buscador: queda encima
    UiStyle::setVariant(clearSearchButton, "ghost");
    UiStyle::setIcon(clearSearchButton, "close");
    clearSearchButton.getProperties().set("radius", 12.0f);
    // Pulsarla no le quita el foco al buscador: se sigue escribiendo ahí.
    clearSearchButton.setWantsKeyboardFocus(false);
    clearSearchButton.setMouseClickGrabsKeyboardFocus(false);
    clearSearchButton.onClick = [this] { clearSearch(); };

    categorySidebar.onCategorySelected = [this](const juce::String& category, bool chosen) {
        currentCategoryFilter = category;
        // Elegir una categoría la muestra completa, no mezclada con lo que se buscaba.
        if (chosen) searchBox.clear();
        refresh();
    };

    table.setModel(this);
    UiStyle::styleTable(table);
    table.getHeader().addColumn("", colTitle, 200, 80, -1, juce::TableHeaderComponent::notSortable);
    table.getHeader().addColumn("", colArtist, 150, 60, -1, juce::TableHeaderComponent::notSortable);
    table.getHeader().addColumn("", colLength, 80, 70, 90, juce::TableHeaderComponent::notResizableOrSortable);
    // Solo mientras se busca: de qué categoría es cada resultado.
    table.getHeader().addColumn("", colCategory, 110, 60, -1, juce::TableHeaderComponent::notSortable, 2);
    table.getHeader().setColumnVisible(colCategory, false);
    table.setMultipleSelectionEnabled(true);

    lookAndFeelChanged();
    refresh();
}

LibraryView::~LibraryView() {
    table.setModel(nullptr);
}

void LibraryView::paint(juce::Graphics& g) {
    auto& t = ThemeManager::getInstance();

    // Separador entre la barra de categorías y la tabla.
    g.setColour(t.getOutlineColour());
    g.fillRect(categorySidebar.getRight() + 7, categorySidebar.getY(), 1, categorySidebar.getHeight());

    g.setColour(t.getMutedTextColour());
    g.setFont(UiStyle::ui(13.0f));
    g.drawText(juce::String((int) cachedTracks.size()) + " " + TRANS("tracks_count"), countArea,
               juce::Justification::centredRight, false);

    if (!searchScopeArea.isEmpty()) {
        const auto strip = searchScopeArea.toFloat();
        g.setColour(t.getHighlightColour().withAlpha(0.10f));
        g.fillRoundedRectangle(strip, UiStyle::controlRadius);
        const auto ink = t.getHighlightColour().interpolatedWith(t.getPrimaryTextColour(), 0.25f);
        auto content = strip.reduced(10.0f, 0.0f);
        UiStyle::drawIcon(g, "search", content.removeFromLeft(14.0f).withSizeKeepingCentre(13.0f, 13.0f), ink);
        content.removeFromLeft(8.0f);
        g.setColour(ink);
        g.setFont(UiStyle::ui(13.0f));
        g.drawText(TRANS("library_search_scope_all"), content, juce::Justification::centredLeft, true);
    }
}

void LibraryView::paintOverChildren(juce::Graphics& g) {
    auto& t = ThemeManager::getInstance();
    UiStyle::drawIcon(g, "search", searchBox.getBounds().toFloat().removeFromLeft(34.0f).withSizeKeepingCentre(15.0f, 15.0f),
                      t.getMutedTextColour());

    if (cachedTracks.empty()) {
        auto area = table.getBounds().withTrimmedTop(table.getHeaderHeight());
        if (searchBox.getText().isNotEmpty())
            UiStyle::drawEmptyState(g, area, "search", TRANS("library_no_results"), "\"" + searchBox.getText() + "\"");
        else
            UiStyle::drawEmptyState(g, area, "music", TRANS("library_empty_title"), TRANS("library_empty_hint"));
    }
}

void LibraryView::resized() {
    auto area = getLocalBounds().withTrimmedTop(UiStyle::gap);

    categorySidebar.setBounds(area.removeFromLeft(210));
    area.removeFromLeft(16);

    auto toolbar = area.removeFromTop(UiStyle::controlHeight);
    refreshButton.setBounds(toolbar.removeFromRight(UiStyle::controlHeight));
    toolbar.removeFromRight(4);
    countArea = toolbar.removeFromRight(90);
    toolbar.removeFromRight(8);
    onlineButton.setBounds(toolbar.removeFromRight(UiStyle::controlHeight));
    toolbar.removeFromRight(4);
    searchBox.setBounds(toolbar);
    clearSearchButton.setBounds(toolbar.removeFromRight(30).withSizeKeepingCentre(24, 24));

    area.removeFromTop(UiStyle::gap);
    searchScopeArea = {};
    if (showingSearch) {
        searchScopeArea = area.removeFromTop(26);
        area.removeFromTop(6);
    }
    table.setBounds(area);

    // Debajo del aviso "Sin resultados" (ver paintOverChildren).
    const auto empty = area.withTrimmedTop(table.getHeaderHeight());
    const int buttonWidth = juce::jmin(empty.getWidth() - 24, onlineEmptyButton.getBestWidthForHeight(34) + 44);
    onlineEmptyButton.setBounds(empty.getCentreX() - buttonWidth / 2, empty.getCentreY() + 62, buttonWidth, 34);

    const int lengthWidth = 80;
    const int flexible = juce::jmax(120, table.getWidth() - lengthWidth - table.getViewport()->getScrollBarThickness());
    const int categoryWidth = showingSearch ? (int) (flexible * 0.26f) : 0;
    const int titleWidth = (int) ((flexible - categoryWidth) * 0.58f);
    table.getHeader().setColumnWidth(colTitle, titleWidth);
    table.getHeader().setColumnWidth(colArtist, flexible - categoryWidth - titleWidth);
    if (showingSearch) table.getHeader().setColumnWidth(colCategory, categoryWidth);
    table.getHeader().setColumnWidth(colLength, lengthWidth);
}

void LibraryView::lookAndFeelChanged() {
    auto& t = ThemeManager::getInstance();
    searchBox.setTextToShowWhenEmpty(TRANS("search_placeholder"), t.getMutedTextColour());
    clearSearchButton.setTooltip(TRANS("tip_clear_search"));
    refreshButton.setTooltip(TRANS("btn_refresh"));
    onlineButton.setTooltip(TRANS("tip_online_search"));
    onlineEmptyButton.setTooltip(TRANS("tip_online_search"));

    table.getHeader().setColumnName(colTitle, TRANS("header_title"));
    table.getHeader().setColumnName(colArtist, TRANS("header_artist"));
    table.getHeader().setColumnName(colLength, TRANS("header_length"));
    table.getHeader().setColumnName(colCategory, TRANS("header_category"));
    table.setColour(juce::ListBox::backgroundColourId, t.getPanelBackgroundColour());

    if (showingSearch) refresh();  // los nombres de las categorías del sistema van traducidos
    table.repaint();
    categorySidebar.sendLookAndFeelChange();
    repaint();
}

bool LibraryView::isSearching() const {
    return searchBox.getText().trim().isNotEmpty();
}

void LibraryView::clearSearch() {
    searchBox.clear();  // clear() no avisa por onTextChange
    refresh();
    if (searchBox.isShowing()) searchBox.grabKeyboardFocus();
}

void LibraryView::refresh() {
    // Con texto, en toda la biblioteca; la categoría elegida queda para cuando se borre.
    const auto query = searchBox.getText().trim();
    const bool searching = query.isNotEmpty();
    cachedTracks = library.search(query, searching ? juce::String() : currentCategoryFilter);

    categoriesByTrack.clear();
    categoryNames.clear();
    if (searching)
        for (const auto& c : library.getCategories())
            categoryNames.emplace_back(c.id, MusicLibrary::getDisplayName(c));

    updateSearchLayout();
    table.updateContent();
    categorySidebar.refreshCategories();

    // Lo que no está en la biblioteca, a un clic de buscarlo en internet.
    onlineEmptyButton.setVisible(cachedTracks.empty() && query.isNotEmpty());
    if (onlineEmptyButton.isVisible()) {
        const auto shown = query.length() > 40 ? query.substring(0, 38).trimEnd() + "..." : query;
        onlineEmptyButton.setButtonText(TRANS("library_search_online").replace("%1", shown));
        resized();
    }
    repaint();
}

void LibraryView::updateSearchLayout() {
    clearSearchButton.setVisible(searchBox.getText().isNotEmpty());
    const bool searching = isSearching();
    categorySidebar.setSearching(searching);
    if (searching == showingSearch) return;

    // La franja "Buscando en todas las categorías" y la columna de categoría.
    showingSearch = searching;
    table.getHeader().setColumnVisible(colCategory, searching);
    resized();
    repaint();
}

juce::String LibraryView::categoriesOf(const TrackInfo& track) {
    if (const auto found = categoriesByTrack.find(track.id); found != categoriesByTrack.end())
        return found->second;
    const auto ids = library.getTrackCategories(track.id);
    juce::StringArray names;
    for (const auto& [id, name] : categoryNames)
        if (std::find(ids.begin(), ids.end(), id) != ids.end()) names.add(name);
    return categoriesByTrack[track.id] = names.joinIntoString(", ");
}

void LibraryView::setDecks(Deck* dA, Deck* dB) { deckA = dA; deckB = dB; }
void LibraryView::setPlaylist(Playlist* p) { playlist = p; }

int LibraryView::getNumRows() { return static_cast<int>(cachedTracks.size()); }

void LibraryView::paintRowBackground(juce::Graphics& g, int rowNumber, int, int height, bool rowIsSelected) {
    auto& t = ThemeManager::getInstance();
    if (rowIsSelected) {
        g.fillAll(t.getSelectionColour());
        g.setColour(t.getHighlightColour());
        g.fillRect(0, 0, 3, height);
    } else if (rowNumber % 2) {
        g.fillAll(t.getPrimaryTextColour().withAlpha(0.025f));
    }
}

void LibraryView::paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool) {
    if (rowNumber >= (int) cachedTracks.size()) return;

    auto& t = ThemeManager::getInstance();
    const auto& track = cachedTracks[(size_t) rowNumber];
    const auto area = juce::Rectangle<int>(width, height).reduced(8, 0);

    if (columnId == colTitle) {
        // Por revisar: se puede poner al aire a mano, pero AutoDJ no la usa todavía.
        auto textArea = area;
        if (track.isPending()) {
            g.setColour(t.getWarningColour());
            g.fillEllipse(textArea.removeFromLeft(8).toFloat().withSizeKeepingCentre(7.0f, 7.0f));
            textArea.removeFromLeft(7);
        }
        g.setColour(track.isPending() ? t.getSecondaryTextColour() : t.getPrimaryTextColour());
        g.setFont(UiStyle::ui(14.5f));
        g.drawText(TrackNaming::display(track.title), textArea, juce::Justification::centredLeft, true);
    } else if (columnId == colArtist) {
        g.setColour(t.getSecondaryTextColour());
        g.setFont(UiStyle::ui(14.0f));
        g.drawText(TrackNaming::display(track.artist), area, juce::Justification::centredLeft, true);
    } else if (columnId == colLength) {
        g.setColour(t.getSecondaryTextColour());
        g.setFont(UiStyle::mono(13.0f));
        g.drawText(UiStyle::formatTime(track.duration), area, juce::Justification::centredRight, false);
    } else if (columnId == colCategory) {
        const auto names = categoriesOf(track);
        g.setColour(names.isEmpty() ? t.getMutedTextColour() : t.getSecondaryTextColour());
        g.setFont(UiStyle::ui(13.0f));
        g.drawText(names.isEmpty() ? TRANS("uncategorized") : names, area, juce::Justification::centredLeft, true);
    }
}

void LibraryView::cellDoubleClicked(int rowNumber, int, const juce::MouseEvent&) {
     if (rowNumber >= (int) cachedTracks.size()) return;

    auto* dialog = new TrackDetailsDialog(library, cachedTracks[(size_t) rowNumber]);
    juce::DialogWindow::LaunchOptions opt;
    opt.content.setOwned(dialog);
    opt.dialogTitle = TRANS("track_info");
    opt.dialogBackgroundColour = ThemeManager::getInstance().getBaseBackgroundColour();
    opt.escapeKeyTriggersCloseButton = true;
    opt.useNativeTitleBar = true;
    opt.resizable = true;

    auto* w = opt.launchAsync();
    w->centreWithSize(dialog->getWidth(), dialog->getHeight());

    dialog->onSave = [this] { refresh(); };
    dialog->onCancel = [w] { w->closeButtonPressed(); };
}

juce::var LibraryView::getDragSourceDescription(const juce::SparseSet<int>& selectedRows) {
    if (selectedRows.isEmpty()) return {};
    juce::StringArray paths;
    for (int i = 0; i < selectedRows.size(); ++i) {
        int row = selectedRows[i];
        if (row < (int) cachedTracks.size()) paths.add(cachedTracks[(size_t) row].path);
    }
    if (paths.isEmpty()) return {};
    return "track_list_" + paths.joinIntoString("|");
}

void LibraryView::cellClicked(int rowNumber, int, const juce::MouseEvent& e) {
    if (!e.mods.isPopupMenu() || rowNumber >= (int) cachedTracks.size()) return;

    if (!table.isRowSelected(rowNumber)) {
        table.deselectAllRows();
        table.selectRow(rowNumber);
    }

    auto selectedRows = table.getSelectedRows();
    if (selectedRows.isEmpty()) return;

    juce::PopupMenu m;
    if (selectedRows.size() == 1) {
        m.addItem(1, TRANS("menu_play_now"));
        m.addSeparator();
    }
    m.addItem(2, TRANS("menu_add_to_start"));
    m.addItem(3, TRANS("menu_add_to_end"));
    if (cartPlayer != nullptr && selectedRows.size() == 1)
        m.addSubMenu(TRANS("menu_assign_cart"), CartwallView::createAssignMenu(*cartPlayer, 4000));
    m.addSeparator();

    auto categories = library.getCategories();
    juce::PopupMenu addCatMenu;
    for (const auto& cat : categories) addCatMenu.addItem(1000 + cat.id, MusicLibrary::getDisplayName(cat));
    m.addSubMenu(TRANS("menu_add_to_category"), addCatMenu);

    juce::PopupMenu removeCatMenu;
    for (const auto& cat : categories) removeCatMenu.addItem(2000 + cat.id, MusicLibrary::getDisplayName(cat));
    m.addSubMenu(TRANS("menu_remove_from_category"), removeCatMenu);
    m.addItem(3000, TRANS("menu_remove_from_all_categories"));

    m.showMenuAsync(juce::PopupMenu::Options(), [this, selectedRows](int res) {
        auto selectedTracks = [&] {
            std::vector<TrackInfo> tracks;
            for (int i = 0; i < selectedRows.size(); ++i)
                if (selectedRows[i] < (int) cachedTracks.size())
                    tracks.push_back(cachedTracks[(size_t) selectedRows[i]]);
            return tracks;
        };

        if (res == 1 && selectedRows.size() == 1) {
            const auto tracks = selectedTracks();
            if (!tracks.empty() && deckA != nullptr && deckB != nullptr)
                OnAir::requestPlayNow(*deckA, *deckB, tracks.front());
        }
        else if (res == 2 && playlist) {
            playlist->insertTracks(selectedTracks(), 0);
        }
        else if (res == 3 && playlist) {
            for (const auto& t : selectedTracks()) playlist->addTrack(t);
        }
        else if (res >= 1000 && res < 2000) {
            const int catId = res - 1000;
            for (const auto& t : selectedTracks()) {
                auto currentCats = library.getTrackCategories(t.id);
                if (std::find(currentCats.begin(), currentCats.end(), catId) == currentCats.end()) {
                    currentCats.push_back(catId);
                    library.setTrackCategories(t.id, currentCats);
                }
            }
            refresh();
        }
        else if (res >= 2000 && res < 3000) {
            const int catId = res - 2000;
            for (const auto& t : selectedTracks()) {
                auto currentCats = library.getTrackCategories(t.id);
                auto it = std::remove(currentCats.begin(), currentCats.end(), catId);
                if (it != currentCats.end()) {
                    currentCats.erase(it, currentCats.end());
                    library.setTrackCategories(t.id, currentCats);
                }
            }
            refresh();
        }
        else if (res == 3000) {
            for (const auto& t : selectedTracks()) library.setTrackCategories(t.id, {});
            refresh();
        }
        else if (res >= 4000 && res < 4000 + CartPlayer::numCarts && cartPlayer != nullptr) {
            const auto tracks = selectedTracks();
            if (!tracks.empty()) cartPlayer->assignFromLibrary(res - 4000, tracks.front());
        }
    });
}

void LibraryView::visibilityChanged() {
    if (isVisible()) refresh();
}

juce::String LibraryView::getCellTooltip(int rowNumber, int columnId) {
    if (rowNumber < 0 || rowNumber >= (int) cachedTracks.size()) return {};
    const auto& track = cachedTracks[(size_t) rowNumber];
    if (columnId == colCategory && showingSearch) return categoriesOf(track);  // si no cabe completo
    return track.isPending() ? TRANS("tip_track_pending") : juce::String();
}
