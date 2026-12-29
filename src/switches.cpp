// The switches and their settings. One small thread per switch keeps its state
// fresh, so a switch that does not answer never slows the others down.
#include "app.h"
#include "crypto.h"
#include <shlobj.h>
#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

std::wstring wide(const std::string& s) {
    std::wstring r(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &r[0], int(r.size()));
    return r;
}
std::string narrow(const std::wstring& s) {
    std::string r(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), &r[0], int(r.size()), nullptr, nullptr);
    return r;
}

// ---------- files ----------
static std::wstring file(const wchar_t* name) {
    wchar_t dir[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, dir);
    std::wstring d = std::wstring(dir) + L"\\LightIsland";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\" + name;
}
static std::string readFile(const std::wstring& path) {
    std::string r;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return r;
    char part[4096]; DWORD n;
    while (ReadFile(f, part, sizeof part, &n, nullptr) && n) r.append(part, n);
    CloseHandle(f);
    return r;
}
static bool writeFile(const std::wstring& path, const std::string& data) { // never leaves a half-written file
    std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(f, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size();
    CloseHandle(f);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// ---------- settings ----------
Settings settings;

static void pick(std::string& to, const Json& v, std::initializer_list<const char*> allowed) {
    for (auto a : allowed) if (v.str() == a) to = a;
}
void Settings::read(const Json& j) {
    const Json& l = j["look"];
    pick(look.shape, l["shape"], { "island", "panel" });
    pick(look.open, l["open"], { "hover", "click" });
    pick(look.glass, l["glass"], { "clear", "frosted" });
    pick(look.tint, l["tint"], { "dark", "light" });
    pick(look.accent, l["accent"], { "amber", "ice", "mint", "violet", "rose" });
    pick(look.size, l["size"], { "s", "m", "l" });
    look.opacity = std::max(15, std::min(95, l["opacity"].num(look.opacity)));
    look.columns = std::max(2, std::min(4, l["columns"].num(look.columns)));
    pinned = j["pinned"].truth(pinned);
    demo = j["demo"].truth(demo);
    away = j["away"].truth(away);
    for (auto& n : j["names"].o) if (!n.second.str().empty()) names[n.first] = n.second.str();
    for (auto& i : j["icons"].o) { std::string v; pick(v, i.second, { "light", "lamp", "fan", "aircon", "heater", "tv", "plug", "other" }); if (!v.empty()) icons[i.first] = v; }
    for (auto& h : j["hidden"].a) hidden.insert(h.str());
    const Json& a = j["anchor"];
    if (a.type == Json::Object) {
        pick(anchor.h, a["h"], { "left", "center", "right" });
        pick(anchor.v, a["v"], { "top", "bottom" });
        anchor.x = a["x"].num(); anchor.y = a["y"].num(); anchor.known = true;
    }
}
void Settings::load() {
    Json j;
    if (Json::parse(readFile(file(L"settings.json")), j)) read(j);
}
void Settings::save() const {
    Json l = Json::object(), n = Json::object(), h = Json::array(), a = Json::object(), j = Json::object();
    l.set("shape", look.shape).set("open", look.open).set("glass", look.glass).set("tint", look.tint).set("accent", look.accent)
        .set("size", look.size).set("opacity", look.opacity).set("columns", look.columns);
    for (auto& i : names) n.set(i.first, i.second);
    Json c = Json::object();
    for (auto& i : icons) c.set(i.first, i.second);
    for (auto& i : hidden) h.a.push_back(i);
    a.set("h", anchor.h).set("v", anchor.v).set("x", anchor.x).set("y", anchor.y);
    j.set("look", l).set("names", n).set("icons", c).set("hidden", h).set("pinned", pinned).set("demo", demo).set("away", away);
    if (anchor.known) j.set("anchor", a);
    writeFile(file(L"settings.json"), j.dump());
}

// Until the user picks an icon, the name decides. English and Malay words.
std::string guessIcon(const std::string& name) {
    std::string n = " ";
    for (unsigned char c : name) n += isalnum(c) ? char(tolower(c)) : ' ';
    n += ' ';
    auto has = [&](std::initializer_list<const char*> words) { for (auto w : words) if (n.find(w) != std::string::npos) return true; return false; };
    if (has({ "light", "lampu" })) return "light"; // before the rest, so "fan light" is a light
    if (has({ "aircon", "air con", "air cond", "penghawa", " ac " })) return "aircon";
    if (has({ " fan", "kipas" })) return "fan";
    if (has({ "heater", "pemanas" })) return "heater";
    if (has({ " tv ", "television", "televisyen" })) return "tv";
    if (has({ "plug", "socket", "soket" })) return "plug";
    if (has({ " lamp ", "table", "meja" })) return "lamp";
    return "light";
}

// ---------- switches ----------
namespace switches {
using namespace std::chrono;
struct Switch {
    tuya::Device device;
    tuya::State state, wanted, viaCloud; // viaCloud: changes to send through the cloud
    int local = -1, cloud = -1;     // does it answer at home, and is it online at Tuya? -1 = not known yet
    bool refused = false;
    int online = -1; // -1 = not checked yet
    std::string error;
    bool poke = false, stop = false;
    std::condition_variable wake;
};
static std::mutex lock;
static std::vector<std::shared_ptr<Switch>> list;
static HWND window;
static bool isDemo = false, quiet = false;
static std::condition_variable awayWake;
static steady_clock::time_point lookAt{}, looked{};
static std::string awayError;

static bool cloudReady() { return settings.away && !isDemo && !climate::loginNow().id.empty(); } // call with the lock held
static void lookSoon() { lookAt = std::min(lookAt, looked + seconds(15)); awayWake.notify_all(); }

static void store() { // call with the lock held
    Json a = Json::array(), all = Json::object();
    for (auto& s : list) a.a.push_back(s->device.save());
    all.set("switches", a);
    climate::save(all);
    std::string sealed;
    if (crypto::protect(all.dump(), sealed)) writeFile(file(L"switches.dat"), sealed);
}

static void run(std::shared_ptr<Switch> s) {
    std::unique_lock<std::mutex> l(lock);
    int misses = 0;
    while (!s->stop) {
        tuya::Device d = s->device;
        tuya::State wanted, state;
        wanted.swap(s->wanted);
        s->poke = false;
        l.unlock();
        tuya::Result r = tuya::Result::Ok;
        if (!wanted.empty()) r = tuya::write(d, wanted);
        if (r == tuya::Result::Ok) r = tuya::read(d, state); // show what the switch reports, not what was asked
        l.lock();
        if (s->stop) break;
        bool learned = d.version != s->device.version || d.dps != s->device.dps;
        if (d.ip == s->device.ip) s->device.version = d.version;
        s->device.dps = d.dps; s->device.alternate = d.alternate;
        if (r == tuya::Result::Ok) {
            misses = 0; s->local = 1; s->online = 1; s->error.clear(); s->state = state;
            if (learned) store();
        } else if (++misses > 1 || s->local != 1 || !wanted.empty()) { // forgive one missed reply
            bool viaCloud = cloudReady();
            if (s->local != 0) { s->local = 0; s->cloud = -1; if (viaCloud) lookSoon(); }
            s->error = r == tuya::Result::BadKey ? "Key changed. Run setup." : "Not reachable";
            s->online = viaCloud ? s->cloud : 0;
            if (viaCloud && !wanted.empty()) { for (auto& w : wanted) s->viaCloud.insert(w); awayWake.notify_all(); }
        }
        PostMessageW(window, WM_SWITCHES, 0, 0);
        auto pause = seconds(s->local != 1 ? (s->online == 1 ? 20 : 10) : quiet ? 30 : misses ? 1 : 5);
        s->wake.wait_for(l, pause, [&] { return s->stop || s->poke || !s->wanted.empty(); });
    }
}

// Away from home, one thread carries changes and checks through Tuya's cloud.
// The free plan allows about 26,000 requests a month, so it checks seldom: when
// the island opens, after a change, and otherwise every ten minutes.
static void runAway() {
    std::unique_ptr<tuya::Cloud> cloud;
    tuya::Login used;
    std::unique_lock<std::mutex> l(lock);
    for (;;) {
        std::shared_ptr<Switch> job; bool anyAway = false, ready = cloudReady();
        for (auto& s : list) { if (!s->viaCloud.empty() && !job) job = s; anyAway |= s->local == 0; }
        bool look = ready && anyAway && !quiet && steady_clock::now() >= lookAt;
        if (!ready) { for (auto& s : list) { s->viaCloud.clear(); if (s->local == 0 && s->online) { s->online = 0; s->cloud = -1; PostMessageW(window, WM_SWITCHES, 0, 0); } } awayError.clear(); lookAt = {}; }
        if (!ready || (!job && !look)) { awayWake.wait_for(l, seconds(3)); continue; }
        tuya::Login who = climate::loginNow();
        if (!cloud || who.id != used.id || who.secret != used.secret || who.host != used.host) { cloud.reset(new tuya::Cloud(who)); used = who; }
        if (job) {
            tuya::Device d = job->device; tuya::State want; want.swap(job->viaCloud);
            bool learn = d.codes.empty();
            l.unlock();
            std::string e = learn ? cloud->describe(d) : "";
            if (e.empty()) e = cloud->set(d, want);
            l.lock();
            if (job->stop) continue;
            if (learn && !d.codes.empty()) { job->device.codes = d.codes; store(); }
            awayError = e;
            if (e.empty()) { for (auto& w : want) job->state[w.first] = w.second; job->cloud = 1; if (job->local != 1) job->online = 1; }
            else job->refused = true;
            // Look again shortly: Tuya needs a moment to hear back from the switch
            looked = steady_clock::now() - seconds(11); lookSoon();
        } else {
            std::map<std::string, tuya::Cloud::Seen> seen;
            std::vector<tuya::Device> learn;
            for (auto& s : list) if (s->local == 0 && s->device.codes.empty()) learn.push_back(s->device);
            l.unlock();
            std::string e = cloud->look(seen);
            if (e.empty()) for (auto& d : learn) cloud->describe(d);
            l.lock();
            looked = steady_clock::now(); lookAt = looked + minutes(e.empty() ? 10 : 2);
            awayError = e;
            bool learned = false;
            for (auto& s : list) {
                for (auto& d : learn) if (d.id == s->device.id && !d.codes.empty()) { s->device.codes = d.codes; learned = true; }
                if (s->local != 0) continue;
                auto i = seen.find(s->device.id);
                s->cloud = e.empty() && i != seen.end() && i->second.online;
                s->online = s->cloud;
                if (s->cloud && s->viaCloud.empty())
                    for (auto& c : s->device.codes) { auto v = i->second.values.find(c.second); if (v != i->second.values.end()) s->state[c.first] = v->second; }
                if (!s->cloud) s->error = e.empty() ? "Offline" : "Not reachable";
            }
            if (learned) store();
        }
        PostMessageW(window, WM_SWITCHES, 0, 0);
    }
}

std::string message() {
    std::lock_guard<std::mutex> l(lock);
    int away = 0, viaCloud = 0; bool ready = cloudReady();
    for (auto& s : list) { away += s->local == 0; viaCloud += s->local == 0 && s->online == 1; }
    if (isDemo || !away) return "";
    if (ready && !awayError.empty()) return awayError;
    if (viaCloud) return viaCloud == int(list.size()) ? "Away from home. Lights go through Tuya's cloud." : "Some lights are going through Tuya's cloud.";
    if (!ready && settings.away && away == int(list.size())) return "Away from home? Run Set up devices once to control lights from anywhere.";
    return "";
}

static void launch() {
    for (auto& s : list) std::thread(run, s).detach();
}

void start(HWND notify) {
    window = notify;
    Json j; std::string plain;
    if (crypto::unprotect(readFile(file(L"switches.dat")), plain) && Json::parse(plain, j)) {
        climate::load(j);
        std::lock_guard<std::mutex> l(lock);
        for (auto& i : (j.type == Json::Array ? j : j["switches"]).a) { auto s = std::make_shared<Switch>(); if (tuya::Device::load(i, s->device)) list.push_back(s); }
        launch();
    }
    std::thread(runAway).detach();
    std::thread([] {
        tuya::listen([](const std::string& id, const std::string& ip, int version) {
            climate::heard(id, ip, version);
            std::lock_guard<std::mutex> l(lock);
            for (auto& s : list) {
                if (isDemo || s->device.id != id) continue;
                bool moved = s->device.ip != ip || (version && s->device.version != version);
                if (moved) { s->device.ip = ip; if (version) s->device.version = version; store(); }
                if (moved) { s->poke = true; s->wake.notify_all(); }
            }
        }, [] {
            if (climate::missing()) return true;
            std::lock_guard<std::mutex> l(lock);
            for (auto& s : list) if (!isDemo && s->online != 1) return true;
            return false;
        });
    }).detach();
}

static void clear() { for (auto& s : list) { s->stop = true; s->wake.notify_all(); } list.clear(); }

void save() { std::lock_guard<std::mutex> l(lock); if (!isDemo) store(); }

void replace(const std::vector<tuya::Device>& devices) {
    std::lock_guard<std::mutex> l(lock);
    std::map<std::string, std::pair<std::string, int>> known;
    for (auto& s : list) known[s->device.id] = { s->device.ip, s->device.version };
    clear();
    isDemo = false;
    for (auto& d : devices) {
        auto s = std::make_shared<Switch>();
        s->device = d;
        if (d.ip.empty() && known.count(d.id)) { s->device.ip = known[d.id].first; s->device.version = known[d.id].second; }
        lookAt = looked = {};
        list.push_back(s);
    }
    store();
    launch();
}

bool any() { std::lock_guard<std::mutex> l(lock); return !list.empty(); }

void demo() {
    std::lock_guard<std::mutex> l(lock);
    clear();
    isDemo = true;
    struct { const char* name; tuya::State state; } rooms[] = {
        { "Living room", { { 1, true }, { 2, false } } }, { "Bedroom", { { 1, false } } }, { "Kitchen", { { 1, true } } } };
    for (auto& r : rooms) {
        auto s = std::make_shared<Switch>();
        s->device.id = std::string("demo-") + r.name; s->device.name = r.name; s->state = r.state; s->online = 1;
        for (auto& i : r.state) s->device.dps.push_back(i.first);
        list.push_back(s);
    }
}

std::vector<Tile> tiles() {
    std::lock_guard<std::mutex> l(lock);
    std::vector<Tile> r;
    for (size_t i = 0; i < list.size(); i++) {
        auto& s = *list[i];
        std::vector<int> dps = s.device.dps.empty() ? std::vector<int>{ 1 } : s.device.dps;
        for (size_t k = 0; k < dps.size(); k++) {
            Tile t;
            t.key = s.device.id + ":" + std::to_string(dps[k]);
            if (settings.hidden.count(t.key)) continue;
            auto n = settings.names.find(t.key);
            t.name = n != settings.names.end() ? n->second : dps.size() > 1 ? s.device.name + " " + std::to_string(k + 1) : s.device.name;
            auto c = settings.icons.find(t.key); t.icon = c != settings.icons.end() ? c->second : guessIcon(t.name);
            t.device = int(i); t.dp = dps[k]; t.online = s.online; t.error = s.error; t.refused = s.refused;
            t.on = s.state.count(dps[k]) && s.state[dps[k]];
            r.push_back(t);
        }
    }
    return r;
}

void set(const Tile& t, bool on) {
    std::lock_guard<std::mutex> l(lock);
    if (t.device >= int(list.size())) return;
    auto& s = *list[t.device];
    if (t.key.compare(0, s.device.id.size(), s.device.id)) return;
    if (isDemo) { s.state[t.dp] = on; PostMessageW(window, WM_SWITCHES, 0, 0); return; }
    s.refused = false;
    if (s.local == 0 && cloudReady()) { s.viaCloud[t.dp] = on; awayWake.notify_all(); return; }
    s.wanted[t.dp] = on;
    s.wake.notify_all();
}
void refresh() {
    std::lock_guard<std::mutex> l(lock);
    for (auto& s : list) { s->poke = true; s->wake.notify_all(); }
    lookSoon();
}
void setQuiet(bool q) { { std::lock_guard<std::mutex> l(lock); quiet = q; } if (!q) refresh(); }
}
