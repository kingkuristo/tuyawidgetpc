# Light Island

A small glass island for Windows that controls your Smart Life and Tuya Wi-Fi switches, and your air conditioner through a smart IR remote.

![Light Island as a pill, opened, and as an air-con remote](docs/preview.png)

- **One small file.** No installer, and nothing else to install.
- **Local lights.** Switching goes straight over your home network, not through the cloud.
- **Works away from home.** When your home network is out of reach, it goes through Tuya's cloud instead.
- **Air-con remote.** Power, temperature, mode and fan speed, plus the room's temperature and humidity.
- **Out of the way.** A pill shows how many lights are on. Hover to open it.
- **Yours to style.** Clear or frosted glass, dark or light, five colours, three sizes, any position.
- **Keys kept safe.** Switch keys are encrypted for your Windows account. Your Tuya login is kept only for control away from home or an IR remote, and it is encrypted too.

## Get started

1. Download `LightIsland.exe` from [Releases](../../releases) and open it.
2. Choose **Try demo lights** to look around, or connect your own switches as below.

Windows may warn about an unknown publisher because the app is not signed. You can check the file against the SHA-256 on the release page, or [build it yourself](#build-it-yourself). If Windows Firewall asks, allow **private networks** so the app can find your switches.

Needs 64-bit Windows 10 (version 1703 or later) or Windows 11. Frosted glass needs Windows 10 version 2004 or later.

## Connect your switches

Tuya gives each switch a private key. You fetch the keys once through a free developer project.

1. Pair your switches in the Smart Life app as usual.
2. Sign up at [platform.tuya.com](https://platform.tuya.com) and go to **Cloud > Development > Create Cloud Project**. Choose **Smart Home** as the development method.
3. Pick the data center for the country of your Smart Life account. Tuya [lists them here](https://developer.tuya.com/en/docs/iot/oem-app-data-center-distributed?id=Kafi0ku9l07qb).
4. Authorize the suggested services. **IoT Core** must be one of them, and its free trial must be active under **Cloud Services**. For an air conditioner, also add **IR Control Hub Open Service**.
5. In the project, open **Devices > Link App Account > Add App Account** and scan the QR code with Smart Life.
6. In Light Island, open **Set up devices**, then enter the Access ID and Access Secret from the project's Overview page.

Already use [TinyTuya](https://github.com/jasonacox/tinytuya)? Choose **Import devices.json** instead. This covers switches only, not the air-con remote.

At home, switches need Tuya's site again only after adding or re-pairing one.

## Use it

| To do this | Do this |
|---|---|
| Switch a light | Click its tile |
| Rename a switch, change its icon or hide it | Right-click its tile |
| Turn off every light shown | **All off**, or **Lights off** if you also have other things. Only switches with the Light or Lamp icon are turned off |
| Move the island | Drag it. It settles near edges and the middle |
| Change the look | The sliders button |
| Show or hide the island | **Ctrl+Alt+L**, or the icon by the clock |
| Start with Windows, or quit | The **⋯** menu |

With frosted glass on, the island does not appear in screenshots or screen sharing. It has to leave itself out of the picture it blurs. Clear glass does appear.

## Away from home

Leave **Also control lights away from home** ticked in setup. The island always tries your home network first and uses Tuya's cloud only when a switch does not answer there. You can turn this off in the **⋯** menu.

- It needs internet at both ends and an active Tuya trial, which has to be extended from time to time on Tuya's site.
- Tuya's [free trial](https://developer.tuya.com/en/docs/iot/membership-service?id=K9m8k45jwvg9j) allows about 26,000 requests a month and control of 10 devices. The island checks through the cloud only when you open it, after a change, and every ten minutes.

## Air conditioner

You need a Tuya smart IR remote with the air conditioner already added to it in Smart Life. Click its card to open the remote.

- It works through Tuya's cloud, so it needs internet and an active Tuya trial. Tuya's trial expires and has to be extended on its site.
- IR is one-way. The island shows the last command Tuya sent, so it will not notice someone using the original remote.
- While it is off, changes wait until you press **Turn on**.
- Only the modes and speeds Tuya lists for your brand are shown. Tuya's service does not support swing.

## If a switch is not reachable

- Put the PC on the same network as the switch, not guest Wi-Fi, and turn off any VPN.
- Close Smart Life on your phone. Some switches accept only one local connection.
- **Offline** means Tuya cannot reach it either. Check its power and Wi-Fi.
- Run setup again if you re-paired the switch, because its key has changed.

## What works

Wi-Fi switches with one or more channels, on Tuya protocol 3.3, 3.4 and 3.5, and air conditioners behind a Tuya Wi-Fi IR remote. Not supported: TVs and other IR devices, Zigbee and Bluetooth devices behind a hub, battery-powered devices, dimming and colour, protocol 3.1, and screen readers.

## Your data

Everything is in `%APPDATA%\LightIsland`:

- `switches.dat`: device names, addresses and keys, and your Tuya login if it is needed, encrypted with Windows DPAPI
- `settings.json`: the look, position, names and icons you chose

The app contacts Tuya when you press **Connect** in setup, for switches it cannot reach at home if you allow that, and for the air conditioner and room sensor. It has no analytics.

## Build it yourself

On Linux, or Windows with WSL:

```sh
sudo apt install cmake g++-mingw-w64-x86-64
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=mingw.cmake
cmake --build build
```

To run the protocol tests under Wine, against pretend switches:

```sh
pip install tinytuya
cmake -S . -B build-test -DCMAKE_TOOLCHAIN_FILE=mingw.cmake -DTESTING=ON
cmake --build build-test
python3 tests/fake_tuya.py &
LI_PORT=16668 LI_CLOUD=18080 wine build-test/protocol_test.exe
```

| File | Purpose |
|---|---|
| `src/main.cpp` | The island: drawing, animation, mouse and keyboard |
| `src/setup.cpp` | Setup and rename windows |
| `src/switches.cpp` | Switch state and saved settings |
| `src/climate.cpp` | Air conditioners and the room's temperature |
| `src/tuya.cpp` | Tuya local protocol and cloud |
| `src/crypto.cpp`, `src/json.h` | Encryption through Windows, and JSON |

## Credits

The local protocol was worked out by the community. This app follows the behaviour documented in [TinyTuya](https://github.com/jasonacox/tinytuya). [tuya-smart-ir-ac](https://github.com/EnzoD86/tuya-smart-ir-ac) helped with the air-con commands.

Light Island is an independent project. It is not made or endorsed by Tuya or Smart Life.

[MIT License](LICENSE)
