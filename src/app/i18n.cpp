#include "i18n.h"

#include <cstring>
#include <string_view>
#include <unordered_map>

namespace ll {

namespace {
struct Key {
    size_t operator()(const char* s) const { return std::hash<std::string_view>()(s); }
};
struct Eq {
    bool operator()(const char* a, const char* b) const { return std::strcmp(a, b) == 0; }
};
using Table = std::unordered_map<const char*, const char*, Key, Eq>;

const Table kPolish = {
    {"Read answers aloud", "Czytaj odpowiedzi na głos"},
    {"Data folder", "Folder danych"},
    {"Settings, health data and faces are also copied to a folder you pick. It stays when LunaLink is uninstalled: pick it again after reinstalling and everything comes back.", "Ustawienia, dane zdrowotne i tarcze są też kopiowane do wybranego folderu. Zostaje po odinstalowaniu LunaLink: po ponownej instalacji wybierz go znowu, a wszystko wróci."},
    {"Folder:", "Folder:"},
    {"Pick a folder", "Wybierz folder"},
    {"Change the folder", "Zmień folder"},
    {"files restored from the folder.", "plików przywrócono z folderu."},
    {"Spoken language (pl, en...; empty: detect)", "Język mowy (pl, en...; puste: wykrywaj)"},
    {"Health Connect (for Fit and other health apps) needs Android 14 or newer.", "Health Connect (dla Fit i innych aplikacji zdrowotnych) wymaga Androida 14 lub nowszego."},
    {"Connect to Health Connect", "Połącz z Health Connect"},
    {"Send to Health Connect after each sync", "Wysyłaj do Health Connect po każdej synchronizacji"},
    {"Send all days", "Wyślij wszystkie dni"},
    {"Groq API key", "Klucz API Groq"},
    {"Free, no card: console.groq.com, then API Keys.", "Za darmo, bez karty: console.groq.com, potem API Keys."},
    {"Groq speech to text", "Groq mowa na tekst"},
    {"Close", "Zamknij"},
    {"Delete from the phone", "Usunąć z telefonu"},
    {"Install", "Zainstaluj"},
    {"On the phone", "Zapisane w telefonie"},
    {"Previews and saving work for faces installed with LunaLink: the watch cannot send a face back.", "Podgląd i zapis działają dla tarcz zainstalowanych przez LunaLink: zegarek nie potrafi odesłać tarczy do telefonu."},
    {"The watch's music buttons control the phone's player. Showing the song on the watch needs the full build of LunaLink (notification access, which Play Protect blocks for apps installed from a file).", "Przyciski muzyki na zegarku sterują odtwarzaczem w telefonie. Pokazywanie utworu na zegarku wymaga pełnej wersji LunaLink (dostęp do powiadomień, który Play Protect blokuje w aplikacjach instalowanych z pliku)."},
    {"Allow access", "Zezwól na dostęp"},
    {"Answers", "Odpowiada"},
    {"Ask", "Zapytaj"},
    {"Assistant", "Asystent"},
    {"Claude API key", "Klucz API Claude"},
    {"Extra instructions for the assistant", "Dodatkowe instrukcje dla asystenta"},
    {"Gemini API key", "Klucz API Gemini"},
    {"Listens (speech to text)", "Słucha (mowa na tekst)"},
    {"Models and instructions", "Modele i instrukcje"},
    {"Music", "Muzyka"},
    {"Nothing plays right now.", "Teraz nic nie gra."},
    {"OpenAI API key", "Klucz API OpenAI"},
    {"OpenAI speech to text", "OpenAI mowa na tekst"},
    {"Paused:", "Wstrzymane:"},
    {"Playing:", "Gra:"},
    {"Save", "Zapisz"},
    {"Set an API key in LunaLink, on the Assistant tab.", "Ustaw klucz API w LunaLink, w zakładce Asystent."},
    {"The watch's voice button asks the assistant you choose here, with your own API key. Groq is free.", "Przycisk głosowy zegarka pyta asystenta wybranego tutaj, z Twoim własnym kluczem API. Groq jest darmowy."},
    {"Thinking...", "Myślę..."},
    {"To show what the phone plays on the watch and use the watch's music buttons, LunaLink needs notification access.", "Aby pokazywać na zegarku, co gra telefon, i obsługiwać przyciski muzyki z zegarka, LunaLink potrzebuje dostępu do powiadomień."},
    {"Try it", "Wypróbuj"},
    {"Activity", "Aktywność"},
    {"Battery", "Bateria"},
    {"Blood oxygen", "Tlen we krwi"},
    {"Heart rate", "Tętno"},
    {"Heart rate variability", "Zmienność rytmu serca (HRV)"},
    {"Health", "Zdrowie"},
    {"Last sync:", "Ostatnia synchronizacja:"},
    {"No health data yet. Connect the watch: it syncs on every connection.", "Brak danych o zdrowiu. Połącz zegarek: synchronizacja odbywa się przy każdym połączeniu."},
    {"Noise", "Hałas"},
    {"REM", "REM"},
    {"Sleep", "Sen"},
    {"Stress", "Stres"},
    {"Sync now", "Synchronizuj"},
    {"Syncing with the watch", "Synchronizacja z zegarkiem"},
    {"asleep", "snu"},
    {"avg", "śr."},
    {"awake", "czuwanie"},
    {"charging", "ładowanie"},
    {"deep", "głęboki"},
    {"distance", "dystans"},
    {"full", "naładowana"},
    {"kcal", "kcal"},
    {"light", "płytki"},
    {"max", "maks."},
    {"min", "min."},
    {"resting", "spoczynkowe"},
    {"steps", "kroki"},
    {"(no name)", "(bez nazwy)"},
    {"A .zip face folder, a .iwf or a .iwf.lz. A face with the same name is replaced.",
     "Folder tarczy w .zip, plik .iwf albo .iwf.lz. Tarcza o tej samej nazwie zostaje zastąpiona."},
    {"A watch already paired with this phone is listed first. Close realme Link before connecting: the watch talks to one app at a time.",
     "Zegarek sparowany z tym telefonem jest na początku listy. Przed połączeniem zamknij realme Link: zegarek rozmawia naraz tylko z jedną aplikacją."},
    {"Bluetooth on this system comes in a later version. You can still pack faces on the Faces tab.",
     "Bluetooth na tym systemie pojawi się w późniejszej wersji. Tarcze możesz już pakować w zakładce Tarcze."},
    {"Cancel", "Anuluj"},
    {"Connect to the last watch", "Połącz z ostatnim zegarkiem"},
    {"Connected", "Połączono"},
    {"Connecting...", "Łączenie..."},
    {"Copy", "Kopiuj"},
    {"Save to file", "Zapisz do pliku"},
    {"Nothing was heard.", "Nic nie usłyszałem."},
    {"Weather", "Pogoda"},
    {"Measuring on the watch", "Pomiary w zegarku"},
    {"How often the watch measures by itself. More often uses more battery.", "Jak często zegarek mierzy sam. Częściej znaczy większe zużycie baterii."},
    {"As on the watch", "Jak w zegarku"},
    {"Off", "Wyłączone"},
    {"Every", "Co"},
    {"Blood oxygen (SpO2)", "Tlen we krwi (SpO2)"},
    {"Measure stress all day", "Mierz stres przez cały dzień"},
    {"Measuring settings", "Ustawienia pomiarów"},
    {"Your city's forecast (Open-Meteo, free) goes to the watch's weather screen and to the assistant.", "Prognoza dla Twojego miasta (Open-Meteo, za darmo) trafia na ekran pogody w zegarku i do asystenta."},
    {"City", "Miasto"},
    {"Use the phone's location", "Użyj lokalizacji telefonu"},
    {"LunaLink needs permission to use the location.", "LunaLink potrzebuje zgody na dostęp do lokalizacji."},
    {"Allow location", "Zezwól na lokalizację"},
    {"City (when the location is unknown):", "Miasto (gdy lokalizacja jest nieznana):"},
    {"City:", "Miasto:"},
    {"The phone's location is unknown (is location turned on?).", "Lokalizacja telefonu jest nieznana (czy lokalizacja jest włączona?)."},
    {"Type a city to turn weather on.", "Wpisz miasto, by włączyć pogodę."},
    {"Fetching...", "Pobieranie..."},
    {"Refresh the weather", "Odśwież pogodę"},
    {"City not found.", "Nie znaleziono miasta."},
    {"No connection to the weather service.", "Brak połączenia z serwisem pogody."},
    {"Delete", "Usuń"},
    {"Deleting", "Usuwanie"},
    {"Disconnect", "Rozłącz"},
    {"Faces", "Tarcze"},
    {"Find watches", "Szukaj zegarków"},
    {"Install a face from a file", "Zainstaluj tarczę z pliku"},
    {"Installing", "Instalowanie"},
    {"Log", "Log"},
    {"Not connected", "Brak połączenia"},
    {"Pack a face folder (.zip) into the .iwf.lz the watch takes. Path:",
     "Spakuj folder tarczy (.zip) do pliku .iwf.lz dla zegarka. Ścieżka:"},
    {"Pack", "Spakuj"},
    {"Reading faces", "Odczyt tarcz"},
    {"Refresh", "Odśwież"},
    {"Show", "Pokaż"},
    {"Slots used:", "Zajęte sloty:"},
    {"Stop searching", "Przestań szukać"},
    {"Switching to", "Przełączanie na"},
    {"Tap Refresh to read the faces from the watch.", "Dotknij Odśwież, aby odczytać tarcze z zegarka."},
    {"Watch", "Zegarek"},
    {"cannot read the file", "nie można odczytać pliku"},
    {"paired", "sparowany"},
};

const Table* g_table = nullptr;
}  // namespace

void SetLanguage(const std::string& lang) { g_table = lang == "pl" ? &kPolish : nullptr; }

const char* T(const char* english) {
    if (!g_table) return english;
    auto it = g_table->find(english);
    return it == g_table->end() ? english : it->second;
}

}  // namespace ll
