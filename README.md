# Light Island

A small glass island for Windows that controls your Smart Life and Tuya Wi-Fi switches, and your air conditioner through a smart IR remote.

![Light Island open on the desktop, and its air conditioner remote](docs/preview.png)

It rests as a small pill and opens when you point at it:

![Light Island as a pill](docs/pill.png)

- **One small file.** Nothing else to install.
- **Fast lights.** At home, switching goes over your own network, not through the cloud.
- **Works away from home.** It switches to Tuya's cloud when your home network is out of reach.
- **Air conditioner remote.** Power, temperature, mode and fan speed, plus the room's temperature and humidity.
- **Yours to style.** Clear or frosted glass, five colours, three sizes, any position.
- **Private.** Keys are encrypted on your PC, and there is no analytics.

**Contents:** [Install](#1-install) · [Get your Tuya keys](#2-get-your-tuya-keys) · [Connect](#3-connect-your-devices) · [Everyday use](#everyday-use) · [Air conditioner](#air-conditioner) · [Away from home](#away-from-home) · [Fix a problem](#fix-a-problem) · [Your data](#your-data) · [Build it](#build-it-yourself)

## Before you start

You need:

- A PC with 64-bit Windows 10 (version 1703 or later) or Windows 11
- Wi-Fi switches that already work in the **Smart Life** app on your phone
- For an air conditioner: a Tuya Wi-Fi IR remote, with the air conditioner already added to it in Smart Life
- The PC on the same home network as the switches, at least for the first setup

Setup is done once. The longest part is step 2, on Tuya's website.

## 1. Install

1. Download **LightIsland.exe** from the [latest release](../../releases/latest).
2. Move it to a folder where it can stay, such as `Documents`. Then double-click it.
3. If Windows says it protected your PC, choose **More info > Run anyway**. This appears because the app is not signed. You can compare the file with the SHA-256 on the release page first.
4. If Windows Firewall asks, allow **private networks**. The app uses this to find your switches.

The setup window opens. To look around before connecting anything, choose **Try demo lights**.

## 2. Get your Tuya keys

Each switch has a private key that only Tuya can give you. To get the keys, you make a free project on Tuya's website and link your Smart Life account to it.

### Step 1: Make a Tuya developer account

Go to [platform.tuya.com](https://platform.tuya.com) and sign up. This account is separate from your Smart Life account.

### Step 2: Create a project

1. In the left menu, choose **Cloud**, then **Create Cloud Project**.
2. Enter any name and choose any industry.
3. For **Development Method**, choose **Smart Home**.
4. For **Data Center**, choose the one for the country of your Smart Life account:

   | Data center | Some of its countries |
   |---|---|
   | Western America | Malaysia, Indonesia, Philippines, Japan, Korea, United States, Canada, Brazil |
   | Central Europe | United Kingdom, Germany, France, Spain, Italy, Turkey, South Africa, Australia, Singapore |
   | India | India |
   | China | Mainland China |

   Not listed? See [Tuya's full list](https://developer.tuya.com/en/docs/iot/oem-app-data-center-distributed?id=Kafi0ku9l07qb). With the wrong data center, your devices will not show up.

5. Choose **Create**.

### Step 3: Turn on the services

1. When Tuya shows the list of API services, make sure **IoT Core** is included. For an air conditioner, add **IR Control Hub Open Service** too. Then choose **Authorize**.
2. Open **Cloud > Cloud Services > IoT Core** and check that its free trial is active. If not, start or extend it there.

You can add a service later from the project's **Service API** tab.

### Step 4: Link your Smart Life account

1. Open your project and choose the **Devices** tab.
2. Choose **Link App Account** (it may say **Link Tuya App Account**), then **Add App Account**. A QR code appears.
3. On your phone, open Smart Life, go to **Me** and tap the scan icon at the top. Scan the QR code.
4. Tap **Confirm login** on the phone.
5. Back on the website, choose how to link devices and allow them to be **controlled**, not only read. Choose **OK**.

Your devices should now be listed in the **Devices** tab. If the list is empty, fix that before going on.

### Step 5: Copy your two keys

Open the project's **Overview** tab. Keep the page open. You need the **Access ID** and the **Access Secret** in the next part.

> [!WARNING]
> Treat the Access Secret like a password. Anyone who has it can control your linked devices. Never post it or include it in a screenshot.

## 3. Connect your devices

![The Light Island setup window](docs/setup.png)

1. In Light Island, open the setup window. If it is closed, choose **⋯ > Set up devices…**.
2. Paste the **Access ID** and **Access Secret**.
3. Choose the same **Data center** as your Tuya project.
4. Leave **Also control lights away from home** ticked if you want to use it outside your home.
5. Choose **Connect**.

The island opens with your switches. A switch with several buttons gets one tile for each button. They may show **Connecting…** or **Not reachable** for up to a minute the first time, while the app finds them on your network.

If a message appears in the setup window instead, see [Fix a problem](#fix-a-problem).

**Already use [TinyTuya](https://github.com/jasonacox/tinytuya)?** Choose **Import devices.json…** and skip part 2. This adds switches for use at home only. It does not add an air conditioner.

## Everyday use

| To do this | Do this |
|---|---|
| Open the island | Point at it. It closes when you move away |
| Switch something on or off | Click its tile |
| Turn off all lights | **All off** or **Lights off**. Only tiles with a Light or Lamp icon are turned off |
| Move the island | Drag it. It settles near edges and the middle |
| Show or hide the island | **Ctrl+Alt+L**, or the icon by the clock |

### Rename a switch or change its icon

Right-click its tile. The icon also tells the app what is a light, so give fans and heaters their own icon to keep **Lights off** from touching them.

![The right-click menu with its icons](docs/icons.png)

### Change the look

Choose the sliders button at the top.

![The Customise view](docs/customise.png)

- **Clear** glass shows what is behind it. **Frosted** blurs it and needs Windows 10 version 2004 or later.
- With **Frosted**, the island does not appear in screenshots or screen sharing.

### Start with Windows, set up again or quit

Choose **⋯** at the top. You can also bring back hidden switches here.

![The main menu](docs/menu.png)

## Air conditioner

If you added **IR Control Hub Open Service** before connecting, your air conditioner has its own card. Click the card to open the remote, or its power button to turn it on or off.

Added the service later? Choose **⋯ > Set up devices…** and connect again.

- **It needs internet** and an active Tuya trial, because the commands go through Tuya's cloud.
- **IR is one-way.** The island shows the last command, so it will not notice someone using the original remote. "Sent" means Tuya accepted the command.
- **While it is off,** changes wait until you press **Turn on**.
- **Modes and speeds** are the ones Tuya lists for your brand. Tuya's service does not support swing.

## Away from home

There is nothing to switch over. The island tries your home network first and uses Tuya's cloud only for switches that do not answer there. To test it, connect your PC to a phone hotspot, wait about 20 seconds and switch a light.

- It needs internet on your PC and at home, and an active Tuya trial.
- The trial expires. Extend it on Tuya's site under **Cloud > Cloud Services > IoT Core**. Switches at home keep working without it.
- The [free trial](https://www.tuya.com/vas/commodity/IOT_CORE_V2) allows 26,000 requests a month and control of 10 devices. To save requests, the island checks the cloud only when you open it, after a change, and every ten minutes.

To turn this off, untick **⋯ > Control lights away from home**.

## Fix a problem

### Messages in the setup window

| Message | What to do |
|---|---|
| The Access Secret does not match the Access ID | Copy both again from the project's **Overview** tab |
| Tuya does not know this Access ID | Check the ID, and choose the same data center as your project |
| IoT Core is not active | Start or extend its trial under **Cloud > Cloud Services**. Wait a few minutes and try again |
| This project may not use the device service | Add **IoT Core** in the project's **Service API** tab |
| Tuya has no devices for this project | Link your Smart Life account again (part 2, step 4). If devices are still missing, the project is in the wrong data center |
| Add IR Control Hub Open Service | Add it in the project's **Service API** tab, then choose **Connect** again. Your switches already work |
| Your PC's clock is wrong | Turn on **Set time automatically** in Windows |

If the QR code will not link, note that Tuya allows one Smart Life account in at most two projects. Unlink it from an old one first.

### On the tiles

| Tile shows | What to do |
|---|---|
| Not reachable | Put the PC on the same network as the switch, not guest Wi-Fi, and turn off any VPN. Close Smart Life on your phone, because some switches accept one local connection at a time |
| Offline | Tuya cannot reach it either. Check the switch's power and Wi-Fi |
| Key changed. Run setup. | The switch was paired again and has a new key. Choose **⋯ > Set up devices…** and connect again |

### The island is missing

Press **Ctrl+Alt+L**, or click its icon by the clock. If there is no icon, start `LightIsland.exe` again.

### Still stuck?

[Report the problem](../../issues/new/choose). Reports are public, so never include your Access ID, Access Secret, device IDs or local keys, and cover them in screenshots.

If you post one by mistake, delete that project on Tuya's site and create a new one. Editing the report does not remove it, because older versions stay visible.

## Update or remove

- **Update:** choose **⋯ > Quit**, replace `LightIsland.exe` with the new one and open it. Your setup is kept.
- **New PC or Windows account:** run setup again. Saved keys only work for the Windows account that saved them.
- **Remove:** untick **⋯ > Start with Windows**, choose **Quit**, then delete `LightIsland.exe` and the folder `%APPDATA%\LightIsland`. You can also delete your project on Tuya's site.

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
