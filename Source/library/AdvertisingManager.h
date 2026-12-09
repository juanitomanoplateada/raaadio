 

#pragma once

#include <JuceHeader.h>

class MusicLibrary;

// La pauta: el N.º de cuña de cada pista, las franjas de cada número y si la pauta
// automática está activa. Vive en la base de datos de la emisora; cada cambio se guarda al
// momento.
class AdvertisingManager : public juce::ChangeBroadcaster
{
public:
    AdvertisingManager();
    ~AdvertisingManager() override;

    void initialise(MusicLibrary& library);
    void saveData();
    void resetData();

     
     
     
    void setCueNumber(int trackId, int number);
    int getCueNumber(int trackId) const;
    std::vector<int> getTracksWithNumber(int number) const;

     
     
     
    void addSchedule(int number, const juce::String& timeSlot);
    void removeSchedule(int number, const juce::String& timeSlot);
    juce::StringArray getSchedules(int number) const;
    
     
    std::vector<int> getNumbersForTime(const juce::String& timeSlot) const;
    
     
    static bool isValidTimeSlot(const juce::String& timeSlot);

    // Todas las franjas ("HH:MM") que tienen alguna cuña programada, ordenadas.
    juce::StringArray getScheduledSlots() const;

    // Pauta automática: AdScheduler inserta sola la tanda de cada franja en la cola.
    bool isAutoScheduleEnabled() const { return autoSchedule; }
    void setAutoScheduleEnabled(bool enabled);

    // Pietajes: a quién se le certifica cada cuña (Lotería de Boyacá, Gobernación...). Cada
    // cuña tiene uno o ninguno. Los nombres no se repiten (sin distinguir mayúsculas ni tildes).
    juce::StringArray getPietajes() const;  // en orden alfabético
    // Crea uno; false si el nombre queda vacío o ya existe.
    bool addPietaje(const juce::String& name);
    // Le cambia el nombre (también en sus cuñas); false si queda vacío o ya existe otro así.
    bool renamePietaje(const juce::String& oldName, const juce::String& newName);
    // Lo borra; sus cuñas quedan sin pietaje.
    void removePietaje(const juce::String& name);
    // Asigna el pietaje a esas cuñas; vacío las deja sin pietaje.
    void setPietaje(const std::vector<int>& trackIds, const juce::String& name);
    juce::String getPietaje(int trackId) const;  // vacío si no tiene
    int countSpotsWithPietaje(const juce::String& name) const;
    // Sin espacios al principio, al final ni repetidos.
    static juce::String cleanPietajeName(const juce::String& name);

private:
    MusicLibrary* library = nullptr;

    juce::StringArray pietajes;
    std::map<int, juce::String> trackToPietaje;
    int findPietaje(const juce::String& name) const;  // índice, sin distinguir mayúsculas; -1 si no está
    
     
     
    std::map<int, int> trackToNumber;
    
     
    std::map<int, juce::StringArray> numberToSchedule;

    bool autoSchedule = false;
    
    mutable juce::CriticalSection dataLock;

    void loadData();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AdvertisingManager)
};
