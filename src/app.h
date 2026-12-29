// Shared pieces: settings, the list of switches, and the setup windows.
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <set>
#include <string>
#include <vector>
#include "tuya.h"

#define APP_NAME L"Light Island"
enum { WM_SWITCHES = WM_APP + 1, WM_TRAY, WM_SETUP_DONE, WM_SHOW_ISLAND };

std::wstring wide(const std::string& s);
std::string narrow(const std::wstring& s);

struct Look {
    std::string shape = "island", open = "hover", glass = "clear", tint = "dark", accent = "amber", size = "m";
    int opacity = 60, columns = 2;
};
struct Anchor { std::string h = "right", v = "top"; int x = 0, y = 0; bool known = false; };

struct Settings {
    Look look;
    Anchor anchor;
    bool pinned = true, demo = false, away = true; // away: use Tuya's cloud when the home network is out of reach
    std::map<std::string, std::string> names, icons; // by tile; an icon also says what the switch controls
    std::set<std::string> hidden;
    void load();
    void save() const;
    void read(const Json& j); // also reads the names and look of the older Electron widget
};
extern Settings settings;

struct Tile { std::string key, name, error, icon; int device, dp; int online; bool on, refused; };

namespace switches {
void start(HWND notify);          // loads the saved list and begins checking
void replace(const std::vector<tuya::Device>& list); // after setup
void save();
bool any();
void demo();
std::vector<Tile> tiles();        // skips hidden ones
void set(const Tile& t, bool on);
void refresh();
std::string message();            // something to tell the user, or empty
void setQuiet(bool quiet);        // check less often while the island is hidden
}

namespace climate {
struct View {
    std::string id, name, message;
    bool failed;
    tuya::AirState state;
    tuya::Mode limits;       // for the mode it is in
    std::vector<int> modes;  // the ones this brand has
};
void start(HWND notify);
void replace(const tuya::Login& login, const tuya::Home& home);
void demo();
std::vector<View> list();
tuya::Room roomNow();
tuya::Login loginNow();
void forgetLogin();      // unless an IR remote needs it
void change(const std::string& id, const std::string& what, int value = 0); // what: power, temp, mode, fan
void refresh();
void heard(const std::string& id, const std::string& ip, int version);
bool missing();
void save(Json& to);
void load(const Json& from);
}

std::string guessIcon(const std::string& name); // light, lamp, fan, aircon, heater, tv, plug or other
inline bool isLight(const Tile& t) { return t.icon == "light" || t.icon == "lamp"; }

void openSetup(HWND owner);
void openRename(HWND owner, const std::string& key, const std::string& name);
bool dialogMessage(MSG& m);       // keyboard handling for the windows above
bool dialogOpen();
