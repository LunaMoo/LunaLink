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
