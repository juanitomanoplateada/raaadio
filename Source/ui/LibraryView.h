#pragma once

#include <JuceHeader.h>
#include "../library/MusicLibrary.h"
#include "CategorySidebarComponent.h"

class Deck;
class Playlist;
class CartPlayer;

class LibraryView : public juce::Component,
                    public juce::TableListBoxModel
{
public:
    LibraryView(MusicLibrary& library);
    ~LibraryView() override;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void lookAndFeelChanged() override;

    void refresh();

    // Con texto en el buscador se busca en toda la biblioteca, sin importar la categoría
    // elegida; al borrarlo se vuelve a ella.
    bool isSearching() const;
    // Vacía el buscador (la X y Esc) y deja el foco en él.
    void clearSearch();

    void setDecks(Deck* dA, Deck* dB);
    void setPlaylist(Playlist* p);
    void setCartPlayer(CartPlayer* player) { cartPlayer = player; }  // clic derecho: asignar a la botonera
    // Buscar en internet (Deezer y YouTube) lo escrito en el buscador.
    std::function<void(const juce::String& query)> onSearchOnline;

    int getNumRows() override;
    void paintRowBackground(juce::Graphics& g, int rowNumber, int width, int height, bool rowIsSelected) override;
    void paintCell(juce::Graphics& g, int rowNumber, int columnId, int width, int height, bool rowIsSelected) override;
    void cellDoubleClicked(int rowNumber, int columnId, const juce::MouseEvent&) override;
    void cellClicked(int rowNumber, int columnId, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription(const juce::SparseSet<int>& selectedRows) override;
    juce::String getCellTooltip(int rowNumber, int columnId) override;

private:
    MusicLibrary& library;

    CategorySidebarComponent categorySidebar;
    juce::TableListBox table;
    juce::TextButton refreshButton;
    juce::TextButton onlineButton;        // globo junto al buscador
    juce::TextButton onlineEmptyButton;   // "Buscar «...» en internet", si la biblioteca no la tiene
    juce::TextEditor searchBox;
    juce::TextButton clearSearchButton;   // la X dentro del buscador, solo con texto
    juce::Rectangle<int> countArea;
    juce::Rectangle<int> searchScopeArea; // "Buscando en todas las categorías"

    juce::String currentCategoryFilter;   // la elegida en la barra; se recuerda mientras se busca
    std::vector<TrackInfo> cachedTracks;
    bool showingSearch = false;           // lo que muestran ahora la X, la franja y la columna

    // Categorías de cada resultado de la búsqueda, en el orden de la barra (las del sistema
    // primero). Se arman solo para las filas que se dibujan.
    std::vector<std::pair<int, juce::String>> categoryNames;  // id → nombre visible
    std::unordered_map<int, juce::String> categoriesByTrack;
    juce::String categoriesOf(const TrackInfo& track);

    void updateSearchLayout();

    Deck* deckA = nullptr;
    Deck* deckB = nullptr;
    Playlist* playlist = nullptr;
    CartPlayer* cartPlayer = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LibraryView)
};
