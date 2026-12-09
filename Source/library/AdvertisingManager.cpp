 

#include "AdvertisingManager.h"
#include "MusicLibrary.h"
#include "TrackNaming.h"

AdvertisingManager::AdvertisingManager()
{
}

AdvertisingManager::~AdvertisingManager()
{
}

void AdvertisingManager::initialise(MusicLibrary& lib)
{
    library = &lib;
    loadData();
}

void AdvertisingManager::loadData()
{
    juce::ScopedLock sl(dataLock);
    if (library == nullptr) return;

    const auto plan = library->withDatabase([](Database& db) { return db.loadAdPlan(); });
    trackToNumber = plan.numberByTrack;
    numberToSchedule.clear();
    for (const auto& [number, slots] : plan.slotsByNumber)
        for (const auto& slot : slots)
            numberToSchedule[number].add(juce::String(slot));
    autoSchedule = plan.autoSchedule;

    pietajes.clear();
    for (const auto& name : plan.pietajes)
        pietajes.add(juce::String::fromUTF8(name.c_str()));
    pietajes.sortNatural();
    trackToPietaje.clear();
    for (const auto& [trackId, name] : plan.pietajeByTrack)
        trackToPietaje[trackId] = juce::String::fromUTF8(name.c_str());
}

void AdvertisingManager::saveData()
{
    juce::ScopedLock sl(dataLock);
    if (library == nullptr) return;

    Database::AdPlan plan;
    plan.numberByTrack = trackToNumber;
    for (const auto& [number, times] : numberToSchedule)
        for (const auto& t : times)
            plan.slotsByNumber[number].push_back(t.toStdString());
    plan.autoSchedule = autoSchedule;
    for (const auto& name : pietajes)
        plan.pietajes.push_back(name.toStdString());
    for (const auto& [trackId, name] : trackToPietaje)
        plan.pietajeByTrack[trackId] = name.toStdString();

    if (!library->withDatabase([&plan](Database& db) { return db.saveAdPlan(plan); }))
        juce::Logger::writeToLog("AdvertisingManager: could not save the ad plan");
}

void AdvertisingManager::setCueNumber(int trackId, int number)
{
    const juce::ScopedLock sl(dataLock);
    
    if (number < 0) {
        trackToNumber.erase(trackId);
    } else {
        trackToNumber[trackId] = std::min(99, number);  
    }
    
    saveData();  
    sendChangeMessage();
}

int AdvertisingManager::getCueNumber(int trackId) const
{
     
     
     
     
     
     
     
     
     
    
    auto it = trackToNumber.find(trackId);
    if (it != trackToNumber.end())
        return it->second;
    return -1;
}

std::vector<int> AdvertisingManager::getTracksWithNumber(int number) const
{
    std::vector<int> tracks;
    for (auto const& [tid, num] : trackToNumber)
    {
        if (num == number)
            tracks.push_back(tid);
    }
    return tracks;
}

void AdvertisingManager::addSchedule(int number, const juce::String& timeSlot)
{
    const juce::ScopedLock sl(dataLock);
    if (!isValidTimeSlot(timeSlot)) return;
    
     
     
    if (!numberToSchedule[number].contains(timeSlot)) {
        numberToSchedule[number].add(timeSlot);
        numberToSchedule[number].sort(true);  
        saveData();
        sendChangeMessage();
    }
}

void AdvertisingManager::removeSchedule(int number, const juce::String& timeSlot)
{
    const juce::ScopedLock sl(dataLock);
    if (numberToSchedule[number].contains(timeSlot)) {
        numberToSchedule[number].removeString(timeSlot);
        saveData();
        sendChangeMessage();
    }
}

juce::StringArray AdvertisingManager::getSchedules(int number) const
{
    auto it = numberToSchedule.find(number);
    if (it != numberToSchedule.end())
        return it->second;
    return {};
}

bool AdvertisingManager::isValidTimeSlot(const juce::String& timeSlot)
{
     
     
    if (timeSlot.length() != 5) return false;
    if (timeSlot[2] != ':') return false;
    return true;
}

std::vector<int> AdvertisingManager::getNumbersForTime(const juce::String& timeSlot) const
{
    std::vector<int> numbers;
    for (auto const& [num, times] : numberToSchedule)
    {
        if (times.contains(timeSlot))
            numbers.push_back(num);
    }
    std::sort(numbers.begin(), numbers.end());
    return numbers;
}

void AdvertisingManager::resetData() {
    const juce::ScopedLock sl(dataLock);
    trackToNumber.clear();
    numberToSchedule.clear();
    saveData();  
    sendChangeMessage(); 
}

juce::StringArray AdvertisingManager::getScheduledSlots() const
{
    const juce::ScopedLock sl(dataLock);
    juce::StringArray slots;
    for (auto const& [num, times] : numberToSchedule)
        for (const auto& t : times)
            slots.addIfNotAlreadyThere(t);
    slots.sort(false);
    return slots;
}

void AdvertisingManager::setAutoScheduleEnabled(bool enabled)
{
    const juce::ScopedLock sl(dataLock);
    if (autoSchedule == enabled) return;
    autoSchedule = enabled;
    saveData();
    sendChangeMessage();
}

//==============================================================================
juce::String AdvertisingManager::cleanPietajeName(const juce::String& name)
{
    auto words = juce::StringArray::fromTokens(name, " \t\r\n", "");
    words.removeEmptyStrings();
    return words.joinIntoString(" ");
}

int AdvertisingManager::findPietaje(const juce::String& name) const
{
    // Sin mayúsculas ni tildes: "Gobernación" y "GOBERNACION" son el mismo pietaje
    // (equalsIgnoreCase no reconoce las vocales con tilde).
    const auto wanted = TrackNaming::key(name);
    if (wanted.isEmpty()) return -1;
    for (int i = 0; i < pietajes.size(); ++i)
        if (TrackNaming::key(pietajes[i]) == wanted) return i;
    return -1;
}

juce::StringArray AdvertisingManager::getPietajes() const
{
    const juce::ScopedLock sl(dataLock);
    return pietajes;
}

bool AdvertisingManager::addPietaje(const juce::String& name)
{
    const juce::ScopedLock sl(dataLock);
    const auto clean = cleanPietajeName(name);
    if (TrackNaming::key(clean).isEmpty() || findPietaje(clean) != -1) return false;

    pietajes.add(clean);
    pietajes.sortNatural();
    saveData();
    sendChangeMessage();
    return true;
}

bool AdvertisingManager::renamePietaje(const juce::String& oldName, const juce::String& newName)
{
    const juce::ScopedLock sl(dataLock);
    const int index = findPietaje(oldName);
    const auto clean = cleanPietajeName(newName);
    if (index == -1 || TrackNaming::key(clean).isEmpty()) return false;
    const int existing = findPietaje(clean);
    if (existing != -1 && existing != index) return false;  // ya hay otro con ese nombre

    const auto previous = pietajes[index];
    if (previous == clean) return true;
    pietajes.set(index, clean);
    pietajes.sortNatural();
    for (auto& entry : trackToPietaje)
        if (entry.second == previous) entry.second = clean;
    saveData();
    sendChangeMessage();
    return true;
}

void AdvertisingManager::removePietaje(const juce::String& name)
{
    const juce::ScopedLock sl(dataLock);
    const int index = findPietaje(name);
    if (index == -1) return;

    const auto removed = pietajes[index];
    pietajes.remove(index);
    for (auto it = trackToPietaje.begin(); it != trackToPietaje.end();)
        it = it->second == removed ? trackToPietaje.erase(it) : std::next(it);
    saveData();
    sendChangeMessage();
}

void AdvertisingManager::setPietaje(const std::vector<int>& trackIds, const juce::String& name)
{
    const juce::ScopedLock sl(dataLock);
    juce::String stored;  // el nombre tal como está en la lista
    if (name.isNotEmpty()) {
        const int index = findPietaje(cleanPietajeName(name));
        if (index == -1) return;
        stored = pietajes[index];
    }

    for (const int trackId : trackIds) {
        if (stored.isEmpty()) trackToPietaje.erase(trackId);
        else trackToPietaje[trackId] = stored;
    }
    saveData();
    sendChangeMessage();
}

juce::String AdvertisingManager::getPietaje(int trackId) const
{
    const juce::ScopedLock sl(dataLock);
    const auto it = trackToPietaje.find(trackId);
    return it != trackToPietaje.end() ? it->second : juce::String();
}

int AdvertisingManager::countSpotsWithPietaje(const juce::String& name) const
{
    const juce::ScopedLock sl(dataLock);
    const int index = findPietaje(name);
    if (index == -1) return 0;
    int count = 0;
    for (const auto& entry : trackToPietaje)
        if (entry.second == pietajes[index]) ++count;
    return count;
}
