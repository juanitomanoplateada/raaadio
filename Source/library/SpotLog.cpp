#include "SpotLog.h"
#include "AdvertisingManager.h"
#include "../audio/RecordingManager.h"

namespace {

// Hoja carta con las márgenes de Word en español (2,5 cm arriba y abajo, 3 cm a los lados),
// en veinteavos de punto.
constexpr int pageWidth = 12240, pageHeight = 15840;
constexpr int marginTopBottom = 1417, marginSides = 1701;
constexpr int tableWidth = pageWidth - 2 * marginSides;
constexpr int columnWidth = tableWidth / 2;
constexpr int rowHeight = 425;  // 0,75 cm

juce::String xmlEscape(const juce::String& text)
{
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;");
}

// Un párrafo en Arial 11, sin espacio antes ni después.
juce::String paragraph(const juce::String& text)
{
    return "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\"/></w:pPr><w:r><w:rPr>"
           "<w:rFonts w:ascii=\"Arial\" w:hAnsi=\"Arial\" w:cs=\"Arial\"/><w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/>"
           "</w:rPr><w:t xml:space=\"preserve\">" + xmlEscape(text) + "</w:t></w:r></w:p>";
}

juce::String tableRow(const juce::String& first, const juce::String& second, bool header)
{
    juce::String xml;
    // La fila de títulos se repite arriba de cada página.
    xml << "<w:tr><w:trPr>" << (header ? "<w:tblHeader/>" : "")
        << "<w:trHeight w:val=\"" << rowHeight << "\"/></w:trPr>";
    for (const auto* text : { &first, &second })
        xml << "<w:tc><w:tcPr><w:tcW w:w=\"" << columnWidth << "\" w:type=\"dxa\"/><w:vAlign w:val=\"center\"/></w:tcPr>"
            << paragraph(*text) << "</w:tc>";
    return xml << "</w:tr>";
}

juce::String documentXml(const juce::String& pietaje, const juce::StringArray& times)
{
    juce::String xml;
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
           "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>"
        << paragraph(pietaje)
        << "<w:tbl><w:tblPr><w:tblW w:w=\"" << tableWidth << "\" w:type=\"dxa\"/><w:tblBorders>";
    for (const char* side : { "top", "left", "bottom", "right", "insideH", "insideV" })
        xml << "<w:" << side << " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"000000\"/>";
    xml << "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"108\" w:type=\"dxa\"/>"
           "<w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>"
        << "<w:gridCol w:w=\"" << columnWidth << "\"/><w:gridCol w:w=\"" << columnWidth << "\"/></w:tblGrid>"
        << tableRow("#", TRANS("pietaje_doc_time"), true);
    for (int i = 0; i < times.size(); ++i)
        xml << tableRow(juce::String(i + 1), times[i], false);
    xml << "</w:tbl><w:p/><w:sectPr><w:pgSz w:w=\"" << pageWidth << "\" w:h=\"" << pageHeight << "\"/>"
        << "<w:pgMar w:top=\"" << marginTopBottom << "\" w:right=\"" << marginSides << "\" w:bottom=\"" << marginTopBottom
        << "\" w:left=\"" << marginSides << "\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/></w:sectPr>"
        << "</w:body></w:document>";
    return xml;
}

} // namespace

SpotLog::SpotLog(AdvertisingManager& adsManager, RecordingManager& recordingManager)
    : ads(adsManager), recorder(recordingManager)
{
    recorder.addChangeListener(this);
}

SpotLog::~SpotLog()
{
    recorder.removeChangeListener(this);
    finish();  // la app se cierra grabando: lo que no se pudo escribir se intenta otra vez
}

juce::File SpotLog::documentFor(const juce::File& rec, const juce::String& pietaje)
{
    return rec.getSiblingFile(rec.getFileNameWithoutExtension() + " - " + juce::File::createLegalFileName(pietaje) + ".docx");
}

juce::Array<juce::File> SpotLog::getDocuments() const
{
    juce::Array<juce::File> files;
    for (const auto& entry : documents) files.add(entry.second);
    return files;
}

juce::String SpotLog::formatTime(double seconds, int part)
{
    const int total = juce::jmax(0, (int) seconds);
    const int hours = total / 3600, minutes = (total / 60) % 60, rest = total % 60;
    auto text = hours > 0 ? juce::String::formatted("%d:%02d:%02d", hours, minutes, rest)
                          : juce::String::formatted("%d:%02d", minutes, rest);
    if (part > 1) text << " (" << TRANS("pietaje_doc_part") << " " << part << ")";
    return text;
}

juce::MemoryBlock SpotLog::createDocument(const juce::String& pietaje, const juce::StringArray& times)
{
    // Lo mínimo que Word necesita: el índice de tipos, la relación al documento y el documento.
    const juce::String contentTypes =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/word/document.xml\" "
        "ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
        "</Types>";
    const juce::String relationships =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" "
        "Target=\"word/document.xml\"/></Relationships>";

    juce::ZipFile::Builder zip;
    const auto now = juce::Time::getCurrentTime();
    auto add = [&zip, &now](const juce::String& path, const juce::String& text) {
        zip.addEntry(new juce::MemoryInputStream(text.toRawUTF8(), text.getNumBytesAsUTF8(), true), 9, path, now);
    };
    add("[Content_Types].xml", contentTypes);
    add("_rels/.rels", relationships);
    add("word/document.xml", documentXml(pietaje, times));

    juce::MemoryOutputStream out;
    zip.writeToStream(out, nullptr);
    return out.getMemoryBlock();
}

void SpotLog::trackAired(const TrackInfo& track)
{
    if (recorder.getState() != RecordingManager::Recording || track.id < 0) return;
    const auto pietaje = ads.getPietaje(track.id);
    if (pietaje.isEmpty()) return;  // sin pietaje no hay a quién certificarle

    const auto current = recorder.getLastRecording();
    if (current != recording) {
        finish();  // la grabación anterior, si quedó abierta
        recording = current;
        entries.clear();
        documents.clear();
        unsaved.clear();
    }
    open = true;

    const auto position = recorder.getPosition();
    entries.push_back({ pietaje, position.part, position.seconds });
    writeDocument(pietaje, false);
}

void SpotLog::changeListenerCallback(juce::ChangeBroadcaster*)
{
    // Se guardó la grabación (o ya empezó otra).
    if (open && (recorder.getState() == RecordingManager::Idle || recorder.getLastRecording() != recording))
        finish();
}

void SpotLog::finish()
{
    if (!open) return;
    open = false;
    const auto pending = unsaved;  // writeDocument la modifica
    for (const auto& pietaje : pending)
        writeDocument(pietaje, true);
}

bool SpotLog::writeDocument(const juce::String& pietaje, bool last)
{
    juce::StringArray times;
    for (const auto& entry : entries)
        if (entry.pietaje == pietaje) times.add(formatTime(entry.offsetSeconds, entry.part));
    if (times.isEmpty() || recording == juce::File()) return true;

    const auto data = createDocument(pietaje, times);
    auto save = [&data](const juce::File& file) {
        // Se escribe aparte y se reemplaza al final: un corte a mitad no deja el documento dañado.
        juce::TemporaryFile temp(file);
        return temp.getFile().replaceWithData(data.getData(), data.getSize()) && temp.overwriteTargetFileWithTemporary();
    };

    const auto known = documents.find(pietaje);
    auto file = known != documents.end() ? known->second : documentFor(recording, pietaje);
    bool ok = save(file);
    if (!ok && last) {
        // Abierto en Word mientras se grababa: para no perder la versión completa, va al lado
        // con otro nombre.
        file = file.getNonexistentSibling();
        ok = save(file);
    }

    if (ok) {
        documents[pietaje] = file;
        unsaved.removeString(pietaje);
    } else {
        unsaved.addIfNotAlreadyThere(pietaje);
        juce::Logger::writeToLog("SpotLog: could not write " + file.getFullPathName());
    }
    return ok;
}
