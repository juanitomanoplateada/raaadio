#pragma once
#include <JuceHeader.h>
#include "../database/Database.h"

class AdvertisingManager;
class RecordingManager;

// Pietajes de una grabación: la constancia, para cada cliente (Lotería de Boyacá,
// Gobernación...), de que sus cuñas salieron al aire.
//
// Mientras REC graba (no en pausa), cada cuña con pietaje que sale al aire, desde un deck con
// AIR o desde la botonera, se anota con el minuto exacto dentro de la grabación. Cada pietaje
// tiene su propio documento de Word junto al WAV ("<grabación> - <pietaje>.docx"), sin mezclarse
// con los demás: el nombre del pietaje y una tabla con el contador (1, 2, 3...) y el tiempo.
// Varias cuñas de un mismo pietaje van en la misma tabla, en el orden en que sonaron. El
// documento se reescribe cada vez que suena una de sus cuñas, así que un cierre inesperado no lo
// pierde. Las cuñas sin pietaje no se anotan.
class SpotLog : private juce::ChangeListener {
public:
    SpotLog(AdvertisingManager& ads, RecordingManager& recorder);
    ~SpotLog() override;

    // Una pista empezó a sonar al aire (Deck::onTrackLog, CartPlayer::onCartPlayed).
    void trackAired(const TrackInfo& track);

    struct Entry {
        juce::String pietaje;
        int part = 1;                // archivo de la grabación: 1 = el primero, 2 = _parte2...
        double offsetSeconds = 0.0;  // dentro de ese archivo
    };

    // La grabación actual (o la última) y lo anotado en ella, en el orden en que sonó.
    juce::File getRecording() const { return recording; }
    const std::vector<Entry>& getEntries() const { return entries; }
    // Los documentos escritos de esa grabación, uno por pietaje.
    juce::Array<juce::File> getDocuments() const;

    static juce::File documentFor(const juce::File& recording, const juce::String& pietaje);
    // "17:50", o "1:15:10" pasada la hora; si quedó en otro archivo, "12:30 (parte 2)".
    static juce::String formatTime(double seconds, int part = 1);
    // El .docx: el nombre del pietaje arriba y la tabla # / TIEMPO.
    static juce::MemoryBlock createDocument(const juce::String& pietaje, const juce::StringArray& times);

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void finish();
    // Escribe el documento del pietaje; last = la grabación terminó (si el archivo está abierto
    // en Word, se guarda con otro nombre para no perderlo).
    bool writeDocument(const juce::String& pietaje, bool last);

    AdvertisingManager& ads;
    RecordingManager& recorder;

    juce::File recording;
    std::vector<Entry> entries;
    std::map<juce::String, juce::File> documents;  // pietaje → documento escrito
    juce::StringArray unsaved;                     // pietajes cuyo último cambio no se pudo escribir
    bool open = false;                             // la grabación de recording sigue en curso

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SpotLog)
};
