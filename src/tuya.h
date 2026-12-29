// Talks to Tuya / Smart Life Wi-Fi switches: over the local network for daily
// use, and to Tuya's cloud only during setup to fetch each switch's key.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "json.h"

namespace tuya {
struct Device {
    std::string id, name, key, ip;
    int version = 0;          // 31, 33, 34 or 35; 0 when not known yet
    std::vector<int> dps;     // the on/off channels
    std::map<int, std::string> codes; // Tuya's cloud name for each channel
    bool alternate = false;   // needs the other status request ("device22")

    Json save() const;
    static bool load(const Json& j, Device& out); // also reads TinyTuya's devices.json
};

enum class Result { Ok, Unreachable, BadKey };
using State = std::map<int, bool>;

Result read(Device& d, State& state);
Result write(Device& d, const State& wanted);

// Listens for switches announcing themselves. Runs until the app closes.
// `wanted` says whether any switch is missing, to know when to ask for them.
void listen(std::function<void(const std::string& id, const std::string& ip, int version)> found, std::function<bool()> wanted);

struct Region { const wchar_t* label; const char* host; };
extern const Region regions[7];
struct Login { std::string host, id, secret; };

// A smart IR remote. Many also measure the room.
struct Hub {
    Device device;
    int tempDp = 101, humidityDp = 102, tempScale = 10;
};
struct Room { bool known = false; double temp = 0; int humidity = 0; };
Result readRoom(Hub& h, Room& out);

// What an air conditioner accepts in one mode. `fans` has one bit per speed.
struct Mode { int id, low, high, fans; };
struct AirCon {
    std::string hub, id, name;
    int index = 0; // Tuya's number for this brand's set of codes
    std::vector<Mode> modes;
};
struct AirState { bool on = false; int mode = 0, temp = 24, fan = 0; }; // mode: 0 cool 1 heat 2 auto 3 fan 4 dry

struct Home {
    std::vector<Device> switches;
    std::vector<Hub> hubs;
    std::vector<AirCon> airCons;
    std::string warning; // set when something was found but may not be used
};

// Functions that return a string return it empty on success, or a message for the user.
class Cloud {
public:
    explicit Cloud(const Login& l);
    ~Cloud();
    std::string fetch(Home& out);
    std::string send(const AirCon& a, const AirState& s);
    std::string status(const AirCon& a, AirState& s);
    std::string room(const std::string& hub, Room& r);
    // Switches, for when the home network is out of reach
    struct Seen { bool online = false; std::map<std::string, bool> values; };
    std::string look(std::map<std::string, Seen>& out); // every device on the account, in one request
    std::string describe(Device& d);                    // fills in `codes`
    std::string set(const Device& d, const State& wanted);
private:
    struct Impl;
    std::unique_ptr<Impl> in;
};
}
