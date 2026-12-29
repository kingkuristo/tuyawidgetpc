#include "tuya.h"
#include "crypto.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <ctime>

using crypto::Bytes;
using std::max; using std::min;
namespace tuya {

// ---------- devices ----------
static bool switchCode(const std::string& c) {
    if (c == "switch" || c == "switch_led") return true;
    return c.size() > 7 && !c.compare(0, 7, "switch_") && c.find_first_not_of("0123456789", 7) == std::string::npos;
}
static int versionOf(const std::string& v) {
    return v.size() >= 3 && v[1] == '.' ? (v[0] - '0') * 10 + (v[2] - '0') : 0;
}

Json Device::save() const {
    Json list = Json::array();
    for (int dp : dps) list.a.push_back(dp);
    Json names = Json::object();
    for (auto& c : codes) names.set(std::to_string(c.first), c.second);
    return Json::object().set("codes", names).set("id", id).set("name", name).set("key", key).set("ip", ip).set("ver", version).set("dps", list);
}

bool Device::load(const Json& j, Device& d) {
    d.id = j["id"].str(); d.key = j["key"].str(); d.name = j["name"].str("Switch"); d.ip = j["ip"].str();
    if (d.name.empty()) d.name = "Switch";
    d.version = j["ver"].type == Json::Number ? j["ver"].num() : versionOf(j["version"].str());
    std::string kind = j["category"].str();
    if (kind == "wnykq" || !kind.compare(0, 9, "infrared_")) return false; // an IR remote, or something it controls
    if (d.id.empty() || d.key.size() != 16 || j["sub"].truth()) return false;
    for (auto& v : j["dps"].a) d.dps.push_back(v.num());
    for (auto& c : j["codes"].o) d.codes[atoi(c.first.c_str())] = c.second.str();
    if (j["mapping"].type == Json::Object && !j["mapping"].o.empty()) {
        for (auto& m : j["mapping"].o) if (switchCode(m.second["code"].str())) { int dp = atoi(m.first.c_str()); d.dps.push_back(dp); d.codes[dp] = m.second["code"].str(); }
        if (d.dps.empty()) return false; // it describes itself and has no switch: a camera or sensor
    }
    std::sort(d.dps.begin(), d.dps.end());
    return true;
}

// ---------- wire format ----------
enum { START = 3, RESP = 4, FINISH = 5, CONTROL = 7, HEARTBEAT = 9, QUERY = 10, CONTROL_NEW = 13, QUERY_NEW = 16, REQ_DEVINFO = 0x25 };
static const size_t MAX_BODY = 4000;

static void put32(Bytes& b, uint32_t v) { for (int s = 24; s >= 0; s -= 8) b += char(v >> s); }
static uint32_t get32(const Bytes& b, size_t i) {
    return uint32_t((unsigned char)b[i]) << 24 | uint32_t((unsigned char)b[i + 1]) << 16 | uint32_t((unsigned char)b[i + 2]) << 8 | (unsigned char)b[i + 3];
}

static Bytes pack55(uint32_t seq, uint32_t cmd, const Bytes& body, const Bytes* macKey) {
    Bytes m;
    put32(m, 0x55AA); put32(m, seq); put32(m, cmd); put32(m, uint32_t(body.size() + (macKey ? 36 : 8)));
    m += body;
    if (macKey) m += crypto::hmac(*macKey, m); else put32(m, crypto::crc32(m));
    put32(m, 0xAA55);
    return m;
}
static Bytes pack66(uint32_t seq, uint32_t cmd, const Bytes& body, const Bytes& key, const Bytes* fixedIv = nullptr) {
    Bytes m, tag, iv = fixedIv ? *fixedIv : crypto::random(12);
    put32(m, 0x6699); m += Bytes(2, 0); put32(m, seq); put32(m, cmd); put32(m, uint32_t(body.size() + 28));
    Bytes sealed = crypto::gcmSeal(key, iv, m.substr(4), body, tag);
    m += iv + sealed + tag;
    put32(m, 0x9966);
    return m;
}

struct Message { uint32_t cmd = 0; Bytes body; };

// Takes one message off the front of `buf`. 1 = got one, 0 = need more, -1 = not valid
static int unpack(Bytes& buf, const Bytes& key, bool mac, Message& out) {
    size_t at55 = buf.find(Bytes("\0\0\x55\xAA", 4)), at66 = buf.find(Bytes("\0\0\x66\x99", 4));
    size_t at = std::min(at55, at66);
    if (at == Bytes::npos) { if (buf.size() > MAX_BODY) return -1; return 0; }
    buf.erase(0, at);
    bool gcm = at66 < at55;
    size_t head = gcm ? 18 : 16;
    if (buf.size() < head) return 0;
    size_t len = get32(buf, head - 4), total = head + len + (gcm ? 4 : 0), tail = gcm ? 16 : mac ? 36 : 8;
    if (len > MAX_BODY || len < tail) return -1;
    if (buf.size() < total) return 0;
    Bytes m = buf.substr(0, total);
    buf.erase(0, total);
    out.cmd = get32(m, head - 8);
    if (gcm) {
        if (len < 28) return -1;
        if (!crypto::gcmOpen(key, m.substr(head, 12), m.substr(4, 14), m.substr(head + 12, len - 28), m.substr(head + len - 16, 16), out.body)) return -1;
    } else {
        out.body = m.substr(head, len - tail);
        if (mac ? crypto::hmac(key, m.substr(0, total - 36)) != m.substr(total - 36, 32)
                : crypto::crc32(m.substr(0, total - 8)) != get32(m, total - 8)) return -1;
    }
    // Replies start with a 4-byte result code
    if (out.body.size() >= 4 && !out.body[0] && !out.body[1] && !out.body[2]) out.body.erase(0, 4);
    return 1;
}

// ---------- one connection ----------
static int port() {
#ifdef LIGHT_ISLAND_TEST
    if (const char* p = getenv("LI_PORT")) return atoi(p);
#endif
    return 6668;
}

class Link {
    SOCKET s = INVALID_SOCKET;
    int ver;
    uint32_t seq = 1;
    Bytes key, buf;
public:
    Link(const Device& d, int version) : ver(version), key(d.key) {
        sockaddr_in to{};
        to.sin_family = AF_INET; to.sin_port = htons(u_short(port()));
        if (inet_pton(AF_INET, d.ip.c_str(), &to.sin_addr) != 1) return;
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) return;
        u_long on = 1; ioctlsocket(s, FIONBIO, &on);
        connect(s, (sockaddr*)&to, sizeof to);
        fd_set w, e; FD_ZERO(&w); FD_SET(s, &w); e = w;
        timeval t{ 3, 0 };
        if (select(0, nullptr, &w, &e, &t) < 1 || !FD_ISSET(s, &w)) { closesocket(s); s = INVALID_SOCKET; return; }
        on = 0; ioctlsocket(s, FIONBIO, &on);
        DWORD ms = 3000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&ms, sizeof ms);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char*)&ms, sizeof ms);
        BOOL yes = TRUE; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&yes, sizeof yes);
    }
    ~Link() { if (s != INVALID_SOCKET) closesocket(s); }
    bool up() const { return s != INVALID_SOCKET; }

    void send(uint32_t cmd, Bytes body) {
        Bytes head = Bytes(ver == 35 ? "3.5" : ver == 34 ? "3.4" : ver == 32 ? "3.2" : "3.3") + Bytes(12, 0), m;
        bool plainHead = cmd == CONTROL || cmd == CONTROL_NEW;
        if (ver == 35) m = pack66(seq, cmd, plainHead ? head + body : body, key);
        else if (ver == 34) m = pack55(seq, cmd, crypto::ecb(key, crypto::pad(plainHead ? head + body : body), true), &key);
        else { body = crypto::ecb(key, crypto::pad(body), true); m = pack55(seq, cmd, plainHead ? head + body : body, nullptr); }
        seq++;
        ::send(s, m.data(), int(m.size()), 0);
    }
    // 1 = message, 0 = silence or closed, -1 = could not be read with this key
    int receive(Message& m) {
        for (;;) {
            int r = unpack(buf, key, ver == 34, m);
            if (r) return r;
            char t[2048];
            int n = recv(s, t, sizeof t, 0);
            if (n <= 0) return 0;
            buf.append(t, n);
        }
    }
    // Versions 3.4 and 3.5 agree on a fresh key for every connection
    Result handshake() {
        if (ver < 34) return Result::Ok;
        Bytes mine = crypto::random(16), real = key;
        send(START, mine);
        Message m;
        int r = receive(m);
        if (r == 0) return Result::Unreachable;
        if (r < 0 || m.cmd != RESP) return Result::BadKey;
        if (ver == 34) m.body = crypto::ecb(real, m.body, false);
        if (m.body.size() < 48 || m.body.substr(16, 32) != crypto::hmac(real, mine)) return Result::BadKey;
        Bytes theirs = m.body.substr(0, 16);
        send(FINISH, crypto::hmac(real, theirs));
        Bytes mix(16, 0), tag;
        for (int i = 0; i < 16; i++) mix[i] = mine[i] ^ theirs[i];
        key = ver == 34 ? crypto::ecb(real, mix, true) : crypto::gcmSeal(real, mine.substr(0, 12), "", mix, tag);
        return Result::Ok;
    }
    // Turns a message body into JSON text. False when the key does not fit.
    bool open(Bytes body, Bytes& text) {
        if (ver == 34) { body = crypto::ecb(key, body, false); if (!crypto::unpad(body)) return false; }
        if (body.size() >= 15 && body[0] == '3' && body[1] == '.') body.erase(0, 15);
        else if (ver < 34 && body.size() > 15 && body.size() % 16 == 15) body.erase(0, 15);
        if (ver < 34) {
            if (body.empty() || body[0] != '{') { body = crypto::ecb(key, body, false); if (!crypto::unpad(body)) return false; }
        }
        text = body;
        return true;
    }
};

static Bytes request(const Device& d, int ver, bool query, const State* wanted, uint32_t& cmd) {
    char now[24]; snprintf(now, sizeof now, "%lld", (long long)time(nullptr));
    Json dps = Json::object();
    if (wanted) for (auto& w : *wanted) dps.set(std::to_string(w.first), w.second);
    if (ver >= 34 && !(query && d.alternate)) {
        cmd = query ? QUERY_NEW : CONTROL_NEW;
        if (query) return "{}";
        return "{\"protocol\":5,\"t\":" + Bytes(now) + ",\"data\":{\"dps\":" + dps.dump() + "}}";
    }
    Bytes who = "\"devId\":" + Json::quote(d.id) + ",\"uid\":" + Json::quote(d.id) + ",\"t\":\"" + now + "\"";
    if (!query) { cmd = CONTROL; return "{" + who + ",\"dps\":" + dps.dump() + "}"; }
    if (!d.alternate) { cmd = QUERY; return "{\"gwId\":" + Json::quote(d.id) + "," + who + "}"; }
    cmd = CONTROL_NEW;
    std::vector<int> ask = d.dps.empty() ? std::vector<int>{ 1, 2, 3, 4 } : d.dps;
    for (int dp : ask) dps.set(std::to_string(dp), Json());
    return "{" + who + ",\"dps\":" + dps.dump() + "}";
}

// Asks for the device's data points until `take` is satisfied with them
using Take = std::function<bool(const Json&)>;
static Result askAs(Device& d, int ver, const Take& take) {
    for (int attempt = 0; attempt < 2; attempt++) {
        Link link(d, ver);
        if (!link.up()) return Result::Unreachable;
        Result r = link.handshake();
        if (r != Result::Ok) return r;
        uint32_t cmd; Bytes body = request(d, ver, true, nullptr, cmd);
        link.send(cmd, body);
        bool retry = false;
        for (int i = 0; i < 4 && !retry; i++) {
            Message m; Bytes text; Json j;
            int got = link.receive(m);
            if (got == 0) return Result::Unreachable;
            if (got < 0) return Result::BadKey;
            if (m.body.empty() || m.cmd == HEARTBEAT) continue;
            if (!link.open(m.body, text)) return Result::BadKey;
            if (text.find("data unvalid") != Bytes::npos && !d.alternate) { d.alternate = retry = true; break; }
            if (!Json::parse(text, j)) return Result::BadKey;
            const Json& dps = j.has("dps") ? j["dps"] : j["data"]["dps"];
            if (dps.type == Json::Object && take(dps)) return Result::Ok;
        }
        if (!retry) return Result::Unreachable;
    }
    return Result::Unreachable;
}
static Result ask(Device& d, const Take& take) {
    if (d.ip.empty()) return Result::Unreachable;
    if (d.version) return askAs(d, d.version, take);
    Result last = Result::Unreachable;
    for (int v : { 33, 34, 35 }) {
        Result r = askAs(d, v, take);
        if (r == Result::Ok) { d.version = v; return r; }
        if (r == Result::BadKey) last = r;
    }
    return last;
}

Result read(Device& d, State& state) {
    return ask(d, [&](const Json& dps) {
        if (d.dps.empty()) // Tuya gave no description: low on/off points are the channels
            for (auto& v : dps.o) { int n = atoi(v.first.c_str()); if (v.second.type == Json::Bool && n >= 1 && n <= 8) d.dps.push_back(n); }
        bool any = false;
        for (int dp : d.dps) { const Json& v = dps[std::to_string(dp)]; if (v.type == Json::Bool) { state[dp] = v.b; any = true; } }
        return any;
    });
}

Result readRoom(Hub& h, Room& out) {
    h.device.dps = { h.tempDp, h.humidityDp };
    return ask(h.device, [&](const Json& dps) {
        const Json& t = dps[std::to_string(h.tempDp)];
        if (t.type != Json::Number) return false;
        out.temp = t.n / h.tempScale; out.humidity = dps[std::to_string(h.humidityDp)].num();
        return out.known = true;
    });
}

Result write(Device& d, const State& wanted) {
    if (d.ip.empty()) return Result::Unreachable;
    int ver = d.version ? d.version : 33;
    Link link(d, ver);
    if (!link.up()) return Result::Unreachable;
    Result r = link.handshake();
    if (r != Result::Ok) return r;
    uint32_t cmd; Bytes body = request(d, ver, false, &wanted, cmd);
    link.send(cmd, body);
    Message m;
    int got = link.receive(m);
    return got > 0 ? Result::Ok : got < 0 ? Result::BadKey : Result::Unreachable;
}

// ---------- finding switches ----------
void listen(std::function<void(const std::string&, const std::string&, int)> found, std::function<bool()> wanted) {
    const Bytes key = crypto::md5("yGAdlopoPVldABfn"); // the same for every Tuya device
    std::vector<SOCKET> socks;
    for (int p : { 6666, 6667, 7000 }) {
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        BOOL yes = TRUE;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&yes, sizeof yes);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(u_short(p));
        if (s != INVALID_SOCKET && !bind(s, (sockaddr*)&a, sizeof a)) socks.push_back(s);
        else if (s != INVALID_SOCKET) closesocket(s);
    }
    ULONGLONG asked = 0;
    for (;;) {
        if (wanted() && (!asked || GetTickCount64() - asked > 20000)) { // version 3.5 answers only when asked
            asked = GetTickCount64();
            char host[256]; addrinfo hint{}, *list = nullptr;
            hint.ai_family = AF_INET;
            if (!gethostname(host, sizeof host) && !getaddrinfo(host, nullptr, &hint, &list)) {
                for (addrinfo* i = list; i; i = i->ai_next) {
                    char ip[32]; inet_ntop(AF_INET, &((sockaddr_in*)i->ai_addr)->sin_addr, ip, sizeof ip);
                    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                    BOOL yes = TRUE; setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char*)&yes, sizeof yes);
                    sockaddr_in from = *(sockaddr_in*)i->ai_addr; from.sin_port = 0;
                    sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons(7000); to.sin_addr.s_addr = INADDR_BROADCAST;
                    if (!bind(s, (sockaddr*)&from, sizeof from)) {
                        Bytes m = pack66(0, REQ_DEVINFO, "{\"from\":\"app\",\"ip\":\"" + Bytes(ip) + "\"}", key);
                        sendto(s, m.data(), int(m.size()), 0, (sockaddr*)&to, sizeof to);
                    }
                    closesocket(s);
                }
                freeaddrinfo(list);
            }
        }
        if (socks.empty()) { Sleep(20000); continue; }
        fd_set r; FD_ZERO(&r);
        for (SOCKET s : socks) FD_SET(s, &r);
        timeval t{ 5, 0 };
        if (select(0, &r, nullptr, nullptr, &t) < 1) continue;
        for (SOCKET s : socks) {
            if (!FD_ISSET(s, &r)) continue;
            char data[4096]; sockaddr_in from{}; int size = sizeof from;
            int n = recvfrom(s, data, sizeof data, 0, (sockaddr*)&from, &size);
            if (n <= 0) continue;
            Bytes buf(data, n); Message m; Json j;
            if (unpack(buf, key, false, m) != 1) continue;
            if (m.body.empty()) continue;
            if (m.body[0] != '{') { m.body = crypto::ecb(key, m.body, false); if (!crypto::unpad(m.body)) continue; }
            while (!m.body.empty() && !m.body.back()) m.body.pop_back();
            if (!Json::parse(m.body, j) || !j.has("gwId")) continue;
            // Use the sender's real address, not the one written in the message
            char ip[32]; inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
            found(j["gwId"].str(), ip, versionOf(j["version"].str()));
        }
    }
}

// ---------- Tuya cloud, used only by setup ----------
const Region regions[7] = {
    { L"Western America (includes Malaysia)", "openapi.tuyaus.com" },
    { L"Eastern America", "openapi-ueaz.tuyaus.com" },
    { L"Central Europe", "openapi.tuyaeu.com" },
    { L"Western Europe", "openapi-weaz.tuyaeu.com" },
    { L"India", "openapi.tuyain.com" },
    { L"China", "openapi.tuyacn.com" },
    { L"Singapore", "openapi-sg.iotbing.com" },
};

struct Cloud::Impl {
    HINTERNET session, conn = nullptr;
    Login login;
    std::string token;
    ULONGLONG expires = 0;
    bool tls = true;

    explicit Impl(const Login& l) : login(l) {
        INTERNET_PORT p = INTERNET_DEFAULT_HTTPS_PORT;
        std::string host = l.host;
#ifdef LIGHT_ISLAND_TEST
        if (getenv("LI_CLOUD")) { host = "127.0.0.1"; p = INTERNET_PORT(atoi(getenv("LI_CLOUD"))); tls = false; }
#endif
        session = WinHttpOpen(L"LightIsland/1.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
        if (session) { WinHttpSetTimeouts(session, 8000, 8000, 10000, 15000); conn = WinHttpConnect(session, std::wstring(host.begin(), host.end()).c_str(), p, 0); }
    }
    ~Impl() { if (conn) WinHttpCloseHandle(conn); if (session) WinHttpCloseHandle(session); if (!login.secret.empty()) SecureZeroMemory(&login.secret[0], login.secret.size()); }

    // Sends one signed request. `post` is the JSON body, or null for a GET. Returns Tuya's
    // code: 0 = success, -1 = no connection.
    int once(const std::string& path, const std::string* post, Json& out) {
        FILETIME ft; GetSystemTimeAsFileTime(&ft);
        long long ms = ((long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000 - 11644473600000LL;
        std::string t = std::to_string(ms), verb = post ? "POST" : "GET";
        std::string sign = crypto::hex(crypto::hmac(login.secret, login.id + token + t + verb + "\n" + crypto::hex(crypto::sha256(post ? *post : "")) + "\n\n" + path), true);
        std::string head = "client_id: " + login.id + "\r\nsign: " + sign + "\r\nt: " + t + "\r\nsign_method: HMAC-SHA256\r\n"
            + (post ? "Content-Type: application/json\r\n" : "") + (token.empty() ? "" : "access_token: " + token + "\r\n");
        std::string body;
        bool ok = false;
        HINTERNET r = conn ? WinHttpOpenRequest(conn, std::wstring(verb.begin(), verb.end()).c_str(), std::wstring(path.begin(), path.end()).c_str(), nullptr, nullptr, nullptr, tls ? WINHTTP_FLAG_SECURE : 0) : nullptr;
        DWORD size = post ? DWORD(post->size()) : 0;
        if (r && WinHttpSendRequest(r, std::wstring(head.begin(), head.end()).c_str(), DWORD(-1), post ? (void*)post->data() : nullptr, size, size, 0) && WinHttpReceiveResponse(r, nullptr)) {
            char part[8192]; DWORD n = 0;
            while ((ok = WinHttpReadData(r, part, sizeof part, &n)) && n && body.size() < 4000000) body.append(part, n);
        }
        if (r) WinHttpCloseHandle(r);
        out = Json();
        if (!ok || !Json::parse(body, out)) return -1;
        return out["success"].truth() ? 0 : out["code"].num(-2);
    }
    int call(const std::string& path, const std::string* post, Json& out) {
        for (int attempt = 0;; attempt++) {
            if (token.empty() || GetTickCount64() > expires) {
                Json j; token.clear();
                int code = once("/v1.0/token?grant_type=1", nullptr, j);
                if (code) { out = j; return code; }
                token = j["result"]["access_token"].str();
                expires = GetTickCount64() + max(60, j["result"]["expire_time"].num(3600) - 120) * 1000ULL;
            }
            int code = once(path, post, out);
            if ((code == 1010 || code == 1011 || code == 1012) && !attempt) { token.clear(); continue; } // the token ran out early
            return code;
        }
    }
    static std::string explain(int code, const Json& j, bool ir = false) {
        switch (code) {
        case 0: return "";
        case -1: return "Could not reach Tuya. Check your internet connection and try again.";
        case 1004: return "The Access Secret does not match the Access ID. Copy both again.";
        case 1005: case 2009: return "Tuya does not know this Access ID. Check it, and check the data center.";
        case 2001: return "That device is offline in Smart Life.";
        case 60001001: return "Your Tuya plan allows no more devices to be controlled from the cloud. The free trial allows 10.";
        case 1013: return "Your PC's clock is wrong. Set the time automatically in Windows, then try again.";
        case 28841001: case 28841002: case 28841004:
            return ir ? "The IR service or IoT Core trial is not active. Check Cloud Services on Tuya's site."
                      : "IoT Core is not active on your Tuya account. Open Cloud Services > IoT Core and start or extend the free trial.";
        case 28841105: case 28841101: case 1106:
            return ir ? "Add IR Control Hub Open Service to your Tuya project, under Service API."
                      : "This project may not use the device service. In your Tuya project, open Service API and add IoT Core.";
        }
        return "Tuya said: " + j["msg"].str("unknown error") + " (code " + std::to_string(code) + ")";
    }
};

Cloud::Cloud(const Login& l) : in(new Impl(l)) {}
Cloud::~Cloud() {}

static std::string escape(const std::string& s) {
    std::string r;
    for (unsigned char c : s) if (isalnum(c) || strchr("-_.~", c)) r += char(c); else { char t[4]; snprintf(t, 4, "%%%02X", c); r += t; }
    return r;
}

std::string Cloud::fetch(Home& out) {
    std::string next;
    int linked = 0;
    for (int page = 0; page < 20; page++) {
        Json list;
        // Parameters must be in alphabetical order for the signature
        int code = in->call("/v1.0/iot-01/associated-users/devices?" + (next.empty() ? "" : "last_row_key=" + escape(next) + "&") + "size=50", nullptr, list);
        if (code) return Impl::explain(code, list);
        for (auto& j : list["result"]["devices"].a) {
            linked++;
            Device d;
            d.id = j["id"].str(); d.name = j["name"].str("Switch"); d.key = j["local_key"].str();
            std::string kind = j["category"].str();
            if (d.id.empty() || j["sub"].truth() || !kind.compare(0, 9, "infrared_")) continue; // things behind an IR remote are read from the remote
            Json spec; bool described = false;
            Hub hub;
            if (!in->call("/v1.1/devices/" + d.id + "/specifications", nullptr, spec))
                for (const char* part : { "functions", "status" })
                    for (auto& f : spec["result"][part].a) {
                        described = true;
                        std::string c = f["code"].str();
                        int dp = f["dp_id"].num();
                        if (dp <= 0) continue;
                        if (c == "temp_current" || c == "va_temperature") {
                            hub.tempDp = dp;
                            Json v; int places = Json::parse(f["values"].str(), v) && v.has("scale") ? v["scale"].num() : 1;
                            hub.tempScale = places == 0 ? 1 : places == 2 ? 100 : 10;
                        }
                        if (c == "humidity_value" || c == "va_humidity" || c == "humidity_current") hub.humidityDp = dp;
                        if (switchCode(c) && std::find(d.dps.begin(), d.dps.end(), dp) == d.dps.end()) { d.dps.push_back(dp); d.codes[dp] = c; }
                    }
            if (kind == "wnykq" || kind == "hwktwkq") {
                d.dps.clear(); hub.device = d;
                out.hubs.push_back(hub);
                Json remotes;
                code = in->call("/v2.0/infrareds/" + d.id + "/remotes", nullptr, remotes);
                if (code) { out.warning = Impl::explain(code, remotes, true); continue; }
                for (auto& r : remotes["result"].a) {
                    if (r["category_id"].num() != 5) continue; // 5 = air conditioner
                    AirCon a;
                    a.hub = d.id; a.id = r["remote_id"].str(); a.name = r["remote_name"].str("Air conditioner"); a.index = r["remote_index"].num();
                    Json can;
                    if (!in->call("/v2.0/iot-03/automations/infrared/devices/" + a.id + "/specifications", nullptr, can))
                        for (auto& m : can["result"]["mode_range"].a) {
                            Mode mode{ m["mode"].num(-1), 99, 0, 0 };
                            for (auto& t : m["temperature_range"].a) {
                                int v = t["temperature"].num();
                                if (v >= 16 && v <= 32) { mode.low = min(mode.low, v); mode.high = max(mode.high, v); }
                                for (auto& f : t["fan_range"].a) { int n = f["fan"].num(-1); if (n >= 0 && n <= 3) mode.fans |= 1 << n; }
                            }
                            if (mode.id >= 0 && mode.id <= 4) a.modes.push_back(mode);
                        }
                    out.airCons.push_back(a);
                }
                continue;
            }
            if (d.key.size() != 16 || (described && d.dps.empty())) continue;
            std::sort(d.dps.begin(), d.dps.end());
            out.switches.push_back(d);
        }
        next = list["result"]["last_row_key"].str();
        if (!list["result"]["has_more"].truth() || next.empty()) break;
    }
    if (!linked) return "Tuya has no devices for this project. Link your Smart Life account under Devices > Link App Account, and check the data center.";
    if (out.switches.empty() && out.airCons.empty() && out.hubs.empty()) return "Your account is linked, but it has nothing this app can control.";
    return "";
}

std::string Cloud::look(std::map<std::string, Seen>& out) {
    std::string next, bare; Json list;
    for (int page = 0; page < 20; page++) {
        int code = in->call("/v1.0/iot-01/associated-users/devices?" + (next.empty() ? "" : "last_row_key=" + escape(next) + "&") + "size=50", nullptr, list);
        if (code) return Impl::explain(code, list);
        for (auto& j : list["result"]["devices"].a) {
            Seen s; s.online = j["online"].truth();
            for (auto& v : j["status"].a) if (v["value"].type == Json::Bool) s.values[v["code"].str()] = v["value"].b;
            out[j["id"].str()] = s;
        }
        next = list["result"]["last_row_key"].str();
        if (!list["result"]["has_more"].truth() || next.empty()) break;
    }
    return "";
}
std::string Cloud::describe(Device& d) {
    Json j;
    int code = in->call("/v1.1/devices/" + d.id + "/specifications", nullptr, j);
    if (code) return Impl::explain(code, j);
    for (const char* part : { "functions", "status" })
        for (auto& f : j["result"][part].a) if (switchCode(f["code"].str())) d.codes[f["dp_id"].num()] = f["code"].str();
    return d.codes.empty() ? "Tuya does not describe this switch, so it only works at home." : "";
}
std::string Cloud::set(const Device& d, const State& wanted) {
    Json list = Json::array(), j;
    for (auto& w : wanted) { auto c = d.codes.find(w.first); if (c != d.codes.end()) list.a.push_back(Json::object().set("code", c->second).set("value", w.second)); }
    if (list.a.empty()) return "Tuya does not describe this switch, so it only works at home.";
    std::string body = Json::object().set("commands", list).dump();
    int code = in->call("/v1.0/iot-03/devices/" + d.id + "/commands", &body, j);
    if (!code && j["result"].type == Json::Bool && !j["result"].b) return "The switch did not accept the command.";
    return Impl::explain(code, j);
}

std::string Cloud::send(const AirCon& a, const AirState& s) {
    // Whole numbers matter: Tuya accepts text here but then sends nothing to the air conditioner
    Json body = Json::object();
    body.set("power", s.on ? 1 : 0).set("mode", s.mode).set("temp", s.temp).set("wind", s.fan);
    std::string text = body.dump(), base = "/v2.0/infrareds/" + a.hub + "/air-conditioners/";
    Json j;
    int code = in->call(base + a.id + "/scenes/command", &text, j);
    if (code == 30100 && a.index) { // some brands only answer this form
        text = body.set("category_id", 5).set("remote_index", a.index).dump();
        code = in->call(base + "testing/scenes/command", &text, j);
    }
    if (!code && j["result"].type == Json::Bool && !j["result"].b) return "The IR remote did not send it. Check that it is online.";
    return Impl::explain(code, j, true);
}

std::string Cloud::status(const AirCon& a, AirState& s) {
    Json j;
    int code = in->call("/v2.0/infrareds/" + a.hub + "/remotes/" + a.id + "/ac/status", nullptr, j);
    if (code) return Impl::explain(code, j, true);
    const Json& r = j["result"];
    s.on = r["power"].type == Json::Bool ? r["power"].b : r["power"].str() == "true" || r["power"].num() == 1;
    int m = r["mode"].num(s.mode), t = r["temp"].num(s.temp), f = r["wind"].num(s.fan);
    if (m >= 0 && m <= 4) s.mode = m;
    if (t >= 16 && t <= 32) s.temp = t;
    if (f >= 0 && f <= 3) s.fan = f;
    return "";
}

std::string Cloud::room(const std::string& hub, Room& r) {
    Json j;
    int code = in->call("/v2.0/cloud/thing/" + hub + "/shadow/properties", nullptr, j);
    if (code) return Impl::explain(code, j);
    for (auto& p : j["result"]["properties"].a) {
        std::string c = p["code"].str();
        if ((c == "temp_current" || c == "va_temperature") && p["value"].type == Json::Number) { r.temp = p["value"].n / 10; r.known = true; }
        if (c == "humidity_value" || c == "va_humidity" || c == "humidity_current") r.humidity = p["value"].num();
    }
    return "";
}
}
