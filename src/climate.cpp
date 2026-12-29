// Air conditioners behind a smart IR remote, and the room's temperature.
// Commands go through Tuya's cloud, which holds the codes for each brand.
// The room is read from the remote over the home network when it allows that.
#include "app.h"
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace climate {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
struct Unit {
    tuya::AirCon info;
    tuya::AirState state;
    std::string message;
    bool dirty = false, failed = false;
    Clock::time_point due;
};
static std::mutex lock;
static std::condition_variable wake;
static std::vector<Unit> units;
static std::vector<tuya::Hub> hubs;
static tuya::Login login;
static tuya::Room room;
static HWND window;
static bool isDemo, askStatus;
static int generation; // changes whenever setup replaces everything

static void tell() { PostMessageW(window, WM_SWITCHES, 0, 0); }

static const tuya::Mode& limits(const Unit& u) {
    static const tuya::Mode usual{ 0, 16, 30, 15 };
    for (auto& m : u.info.modes) if (m.id == u.state.mode) return m;
    return usual;
}
static void fitLimits(Unit& u) { // a brand may not allow every temperature or speed in every mode
    const tuya::Mode& m = limits(u);
    if (m.high) u.state.temp = std::max(m.low, std::min(m.high, u.state.temp));
    if (m.fans && !(m.fans >> u.state.fan & 1)) for (int f = 0; f < 4; f++) if (m.fans >> f & 1) { u.state.fan = f; break; }
}

static void commands() {
    std::unique_ptr<tuya::Cloud> cloud;
    int made = -1;
    std::unique_lock<std::mutex> l(lock);
    for (;;) {
        auto next = Clock::now() + 1h;
        for (auto& u : units) if (u.dirty) next = std::min(next, u.due);
        if (askStatus) next = Clock::now();
        if (next > Clock::now()) { wake.wait_until(l, next); continue; }
        if (made != generation) { cloud.reset(new tuya::Cloud(login)); made = generation; }
        int now = generation;
        if (askStatus) {
            askStatus = false;
            std::vector<tuya::AirCon> all; for (auto& u : units) all.push_back(u.info);
            for (auto& a : all) {
                tuya::AirState s;
                l.unlock(); std::string e = cloud->status(a, s); l.lock();
                if (now != generation) break;
                for (auto& u : units) if (u.info.id == a.id && !u.dirty) { if (e.empty()) { u.state = s; fitLimits(u); if (u.failed) { u.message.clear(); u.failed = false; } } else { u.message = e; u.failed = true; } }
            }
            tell();
            continue;
        }
        for (size_t i = 0; i < units.size(); i++) {
            if (!units[i].dirty || units[i].due > Clock::now()) continue;
            units[i].dirty = false;
            tuya::AirCon a = units[i].info; tuya::AirState s = units[i].state;
            l.unlock(); std::string e = cloud->send(a, s); l.lock();
            if (now != generation) break;
            if (!units[i].dirty) { units[i].message = e.empty() ? "Sent" : e; units[i].failed = !e.empty(); }
            tell();
            break;
        }
    }
}

static void sensors() {
    std::unique_ptr<tuya::Cloud> cloud;
    int made = -1;
    Clock::time_point cloudNext{};
    std::unique_lock<std::mutex> l(lock);
    for (;;) {
        int now = generation; bool got = false;
        auto list = hubs; auto who = login;
        l.unlock();
        tuya::Room r;
        for (auto& h : list) if (!got && tuya::readRoom(h, r) == tuya::Result::Ok) got = true;
        // Some remotes do not answer locally. Ask the cloud, but seldom: the free plan counts requests.
        if (!got && !list.empty() && !who.id.empty() && Clock::now() > cloudNext) {
            if (made != now) { cloud.reset(new tuya::Cloud(who)); made = now; }
            for (auto& h : list) if (!got && cloud->room(h.device.id, r).empty() && r.known) got = true;
            cloudNext = Clock::now() + 10min;
        }
        l.lock();
        if (now == generation) {
            if (got) { room = r; for (auto& h : hubs) for (auto& d : list) if (h.device.id == d.device.id && h.device.ip == d.device.ip) { h.device.version = d.device.version; h.device.alternate = d.device.alternate; } tell(); }
            wake.wait_for(l, 30s, [&] { return now != generation; });
        }
        if (now != generation) cloudNext = {};
    }
}

void start(HWND w) {
    window = w;
    std::thread(commands).detach();
    std::thread(sensors).detach();
}

static void apply(const tuya::Login& who, const std::vector<tuya::Hub>& h, const std::vector<tuya::AirCon>& a) {
    units.clear(); hubs = h; login = who; room = {}; isDemo = false; generation++;
    for (auto& i : a) { Unit u; u.info = i; units.push_back(u); }
    askStatus = !units.empty();
    wake.notify_all();
}
void replace(const tuya::Login& who, const tuya::Home& home) { std::lock_guard<std::mutex> l(lock); apply(who, home.hubs, home.airCons); }

void demo() {
    std::lock_guard<std::mutex> l(lock);
    tuya::AirCon a; a.id = "demo-ac"; a.name = "Bedroom air-con";
    apply({}, {}, { a });
    askStatus = false; isDemo = true; units[0].state.on = true; room.known = true; room.temp = 28.5; room.humidity = 65;
}

void heard(const std::string& id, const std::string& ip, int version) {
    std::lock_guard<std::mutex> l(lock);
    for (auto& h : hubs) if (h.device.id == id && h.device.ip != ip) { h.device.ip = ip; if (version) h.device.version = version; }
}
bool missing() { std::lock_guard<std::mutex> l(lock); for (auto& h : hubs) if (h.device.ip.empty()) return true; return false; }

std::vector<View> list() {
    std::lock_guard<std::mutex> l(lock);
    std::vector<View> r;
    for (auto& u : units) {
        View v; v.id = u.info.id; v.name = u.info.name; v.state = u.state; v.message = u.dirty ? "Sending…" : u.message; v.failed = u.failed && !u.dirty;
        auto n = settings.names.find(u.info.id); if (n != settings.names.end()) v.name = n->second;
        v.limits = limits(u);
        if (u.info.modes.empty()) v.modes = { 0, 1, 2, 3, 4 }; else for (auto& m : u.info.modes) v.modes.push_back(m.id);
        r.push_back(v);
    }
    return r;
}
tuya::Login loginNow() { std::lock_guard<std::mutex> l(lock); return login; }
void forgetLogin() { std::lock_guard<std::mutex> l(lock); if (units.empty() && hubs.empty()) { login = {}; generation++; } }
tuya::Room roomNow() { std::lock_guard<std::mutex> l(lock); return room; }

void change(const std::string& id, const std::string& what, int value) {
    std::lock_guard<std::mutex> l(lock);
    for (auto& u : units) {
        if (u.info.id != id) continue;
        tuya::AirState& s = u.state;
        if (what == "power") s.on = !s.on;
        else if (what == "temp") s.temp += value;
        else if (what == "mode") s.mode = value;
        else if (what == "fan") s.fan = value;
        fitLimits(u);
        // While it is off, changes wait for the power button, so a stray tap never turns it on
        if (!s.on && what != "power") { u.message = "Press Turn on to send"; u.failed = false; continue; }
        if (isDemo) { u.message = "Demo only"; continue; }
        u.dirty = true; u.due = Clock::now() + (what == "power" ? 0ms : 600ms); // several quick taps become one command
        wake.notify_all();
    }
}
void refresh() { // at most once a minute, because Tuya's free plan counts requests
    std::lock_guard<std::mutex> l(lock);
    static Clock::time_point last{};
    if (!isDemo && !units.empty() && Clock::now() - last > 60s) { last = Clock::now(); askStatus = true; wake.notify_all(); } }

// ---------- saved with the switches, in the encrypted file ----------
void save(Json& to) {
    std::lock_guard<std::mutex> l(lock);
    Json h = Json::array(), a = Json::array();
    for (auto& i : hubs) h.a.push_back(Json::object().set("device", i.device.save()).set("t", i.tempDp).set("h", i.humidityDp).set("scale", i.tempScale));
    for (auto& u : units) {
        Json m = Json::array();
        for (auto& i : u.info.modes) m.a.push_back(Json::object().set("id", i.id).set("low", i.low).set("high", i.high).set("fans", i.fans));
        a.a.push_back(Json::object().set("hub", u.info.hub).set("id", u.info.id).set("name", u.info.name).set("index", u.info.index).set("modes", m));
    }
    to.set("hubs", h).set("airCons", a);
    if (!login.id.empty()) to.set("login", Json::object().set("host", login.host).set("id", login.id).set("secret", login.secret));
}
void load(const Json& j) {
    std::vector<tuya::Hub> h; std::vector<tuya::AirCon> a;
    for (auto& i : j["hubs"].a) {
        tuya::Hub b; if (!tuya::Device::load(i["device"], b.device)) continue;
        b.tempDp = i["t"].num(101); b.humidityDp = i["h"].num(102); b.tempScale = std::max(1, i["scale"].num(10)); h.push_back(b);
    }
    for (auto& i : j["airCons"].a) {
        tuya::AirCon c; c.hub = i["hub"].str(); c.id = i["id"].str(); c.name = i["name"].str(); c.index = i["index"].num();
        for (auto& m : i["modes"].a) c.modes.push_back({ m["id"].num(), m["low"].num(16), m["high"].num(30), m["fans"].num(15) });
        a.push_back(c);
    }
    std::lock_guard<std::mutex> l(lock);
    apply({ j["login"]["host"].str(), j["login"]["id"].str(), j["login"]["secret"].str() }, h, a);
}
}
