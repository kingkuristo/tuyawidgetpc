// Checks setup, discovery, reading and switching against fake_tuya.py.
#include "../src/tuya.h"
#include "../src/crypto.h"
#include <winsock2.h>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>

static int failed = 0;
static void check(bool ok, const std::string& what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str()); fflush(stdout); failed += !ok; }

int main() {
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
    Json j;
    check(Json::parse("{\"a\":[1,true,null,\"\\u00e9\\\"\"],\"b\":{}}", j) && j["a"].a[3].s == "\xC3\xA9\"", "json reads escapes");
    check(!Json::parse("{\"a\":}", j) && !Json::parse("[1,2", j), "json refuses broken text");
    std::string sealed, plain;
    check(crypto::protect("secret", sealed) && sealed.find("secret") == std::string::npos && crypto::unprotect(sealed, plain) && plain == "secret", "keys are encrypted on disk");

    tuya::Home none, home;
    check(tuya::Cloud({ "x", "test-access-id", "wrong" }).fetch(none).find("does not match") != std::string::npos, "wrong secret is explained");
    tuya::Cloud cloud({ "x", "test-access-id", "test-access-secret" });
    std::string e = cloud.fetch(home);
    std::vector<tuya::Device>& list = home.switches;
    check(e.empty() && list.size() == 4, "setup finds 4 switches over 2 pages and skips the camera " + e);

    check(home.hubs.size() == 1 && home.airCons.size() == 2 && home.warning.empty(), "the IR remote and its 2 air conditioners are found, the TV is not");
    if (home.airCons.size() == 2) {
        tuya::AirCon &a = home.airCons[0], &b = home.airCons[1]; tuya::AirState s;
        check(a.modes.size() == 3 && a.modes[0].low == 18 && a.modes[0].high == 30 && a.modes[0].fans == 14, "its modes, temperatures and speeds are read");
        check(cloud.status(a, s).empty() && !s.on && s.temp == 25 && s.fan == 2, "status is read");
        s = { true, 4, 21, 3 }; e = cloud.send(a, s); tuya::AirState t;
        check(e.empty() && cloud.status(a, t).empty() && t.on && t.mode == 4 && t.temp == 21 && t.fan == 3, "commands reach it " + e);
        e = cloud.send(b, s); check(e.empty(), "a brand needing the other command form works " + e);
        tuya::Room r; check(cloud.room(home.hubs[0].device.id, r).empty() && r.known && r.temp == 27.4 && r.humidity == 61, "room is read from the cloud");
        tuya::Hub h = home.hubs[0]; h.device.ip = "127.0.0.6"; h.device.version = 33; r = {};
        check(tuya::readRoom(h, r) == tuya::Result::Ok && r.temp == 28.5 && r.humidity == 65, "room is read over the network");
    }

    std::map<std::string, tuya::Cloud::Seen> viaCloud;
    if (!list.empty()) {
        tuya::Device d = list[0]; d.codes.clear();
        check(cloud.look(viaCloud).empty() && viaCloud[d.id].online && viaCloud[d.id].values["switch_1"], "switches are read from the cloud");
        check(cloud.describe(d).empty() && d.codes == list[0].codes && cloud.set(d, { { 2, true } }).empty(), "switches are changed through the cloud");
        viaCloud.clear(); cloud.look(viaCloud); check(viaCloud[d.id].values["switch_2"], "the change is seen");
    }

    std::mutex m; std::map<std::string, std::pair<std::string, int>> seen;
    std::thread([&] { tuya::listen([&](const std::string& id, const std::string& ip, int v) { std::lock_guard<std::mutex> l(m); seen[id] = { ip, v }; }, [] { return true; }); }).detach();
    Sleep(5000);
    { std::lock_guard<std::mutex> l(m); check(seen.size() == 5, "all switches found on the network"); for (auto& d : list) { d.ip = seen[d.id].first; d.version = seen[d.id].second; } }

    for (auto& d : list) {
        tuya::State a, b;
        bool ok = tuya::read(d, a) == tuya::Result::Ok && a.size() == d.dps.size() && !a.empty();
        int dp = d.dps.back(); bool want = !a[dp];
        check(ok, d.name + " (" + std::to_string(d.version) + ") reads");
        check(tuya::write(d, { { dp, want } }) == tuya::Result::Ok && tuya::read(d, b) == tuya::Result::Ok && b[dp] == want, d.name + " switches");
        tuya::Device bad = d; bad.key = "xxxxxxxxxxxxxxxx";
        tuya::Result r = tuya::read(bad, b);
        check(r != tuya::Result::Ok, d.name + " refuses a wrong key");
    }
    tuya::Device guess = list[0]; guess.dps.clear(); guess.version = 0; tuya::State s;
    check(tuya::read(guess, s) == tuya::Result::Ok && s.size() == 3, "works out channels and version by itself");
    printf("%d failed\n", failed);
    ExitProcess(failed);
}
