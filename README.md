# DolphinBar DIY — Open-Source Wii Connector for Android & PC (Pico 2 W)

> **Alternative Project Names:** *DolphinBar DIY* / *Pico Wii Connector* / *DolphinBar-Like Adapter*  
> **Target Platform:** Raspberry Pi Pico 2 W (`RP2350` + `CYW43439`)  
> **Primary Goal:** Native **Mode 4** USB HID Wiimote, Nunchuk & Balance Board passthrough for **Dolphin Emulator on Android** (no root required) and PC.

---

## Table of Contents

1. [Project Motivation & Origin](#1-project-motivation--origin)
2. [Engineering Approach: Why the Raspberry Pi Pico 2 W?](#2-engineering-approach-why-the-raspberry-pi-pico-2-w)
3. [Key Features](#3-key-features)
4. [Requirements & Bill of Materials (BOM)](#4-requirements--bill-of-materials-bom)
5. [Hardware & Electrical Schematics (Full DolphinBar Build)](#5-hardware--electrical-schematics-full-dolphinbar-build)
6. [Software Architecture & Modules](#6-software-architecture--modules)
7. [Quick Start: Build, Flash & Play](#7-quick-start-build-flash--play)
8. [Roadmap & Future Improvements](#8-roadmap--future-improvements)
9. [Sources](#9-sources)

---

## 1. Project Motivation & Origin

Playing classic Nintendo Wii titles on a modern Android smartphone or tablet using the **Dolphin Emulator** is an amazing portable experience—especially for multi-accessory games like ***Family Ski*** (*We Ski*), which simultaneously require:
- A **Wii Remote (Wiimote)** + **Nunchuk** (acting as ski poles), and
- A **Wii Balance Board** (acting as skis).

However, connecting real Wii peripherals to an unrooted Android device hits an immediate roadblock:
1. **Android's native Bluetooth stack** blocks or mishandles the non-standard Bluetooth Classic HID pairing and L2CAP channels used by Wiimotes (particularly newer `RVL-CNT-01-TR` revisions) and the Wii Balance Board (`RVL-WBC-01`).
2. **Standard USB Bluetooth dongles (*Bluetooth HCI Passthrough*)** are not supported on Android without root-level kernel access.
3. **Commercial Mayflash DolphinBar (`W010`) units** solve this by acting as a standalone Bluetooth-to-USB HID bridge (**Mode 4**), which Dolphin on Android natively supports via USB OTG. Unfortunately, the commercial DolphinBar currently costs around **36 EUR**, which is steep if you **already own a battery-powered infrared (IR) LED sensor bar** (or an original Wii bar) and simply need the wireless USB bridge.

**DolphinBar DIY** was born from this exact need: building a **low-cost (under 8–10 EUR), open-source, drop-in replacement** for the commercial DolphinBar using a **Raspberry Pi Pico 2 W**, capable of spoofing the exact Mode 4 USB identity expected by Dolphin while adding modern diagnostics via a toggleable, password-protected Wi-Fi Web Dashboard. 

This project has been done with heavy help of AI. 

---

## 2. Engineering Approach: Why the Raspberry Pi Pico 2 W?

Creating a faithful DolphinBar replacement requires bridging two worlds simultaneously: **Bluetooth Classic (BR/EDR)** on the wireless side and **multi-interface USB Composite HID** on the wired side. Many popular microcontrollers fail one of these two criteria:
- Standard `ESP32-S3` / `ESP32-C3` / `ESP32-C6` boards have native USB or Wi-Fi, **but only support Bluetooth Low Energy (BLE)**—they cannot talk to Wiimotes, which strictly use **Bluetooth Classic (BR/EDR)**.
- Classic `ESP32` (WROOM) chips support Bluetooth Classic, **but lack native USB OTG hardware**, relying on a UART-to-USB bridge chip that cannot emulate a composite USB HID device.

    The **Raspberry Pi Pico 2 W** hits the sweet spot:

| Technical Requirement | Raspberry Pi Pico 2 W Capability | Benefit for DolphinBar DIY |
| :--- | :--- | :--- |
| **Bluetooth Classic (BR/EDR)** | Infineon `CYW43439` radio + **BTstack** (`pico_btstack_classic`) | Opens raw L2CAP `0x0011` (Control) and `0x0013` (Interrupt) channels for up to 4 Wii peripherals, including `-TR` Wiimotes and the Balance Board. |
| **Native Programmable USB** | Hardware USB 1.1 Full-Speed PHY + **TinyUSB** (`tinyusb_device`) | Spoofs the exact `0x057e:0x0306` Vendor/Product IDs and exposes **4 simultaneous USB HID interfaces** recognized natively by Dolphin's open-source `WiimoteReal` driver on Android. |
| **Processing Headroom** | Dual-core `RP2350` at $150\text{ MHz}$ + $520\text{ KB}$ SRAM | Comfortably runs the real-time $100\text{ Hz}$ Bluetooth-to-USB HID bridge alongside a WPA2 Wi-Fi Access Point (`lwIP`) and live telemetry parser. |
| **2.4 GHz Coexistence** | Software-controllable Wi-Fi AP (`cyw43_arch`) | Allows running a rich configuration & test Web Server when needed, and **completely shutting off the Wi-Fi radio during gameplay** to prevent $2.4\text{ GHz}$ antenna contention with Bluetooth. |
| **Minimal External Hardware** | Internal GPIO pull-ups & onboard Flash | Works as a **zero-solder standalone dongle** alongside an existing battery-powered IR bar, or scales up to a full IR DolphinBar with a single MOSFET and IR LEDs. |

---

## 3. Key Features

### USB Identity & Operating Modes (Modes 1 to 4)
- **Mode 4 — Native Dolphin Passthrough (Default for Android & PC):**
  - Emulates the genuine Mayflash DolphinBar USB identity (`idVendor = 0x057e`, `idProduct = 0x0306`).
  - Exposes **4 composite USB HID interfaces** at all times so Dolphin can dynamically hot-plug up to 4 controllers (e.g., 3 Wiimotes + 1 Wii Balance Board in slot 4).
  - Relays raw Wiimote input/output reports (`0x11`–`0x37`) over L2CAP Interrupt (`0xA2` header) for full compatibility with `RVL-CNT-01`, `RVL-CNT-01-TR` (MotionPlus Inside), Nunchuk, Classic Controller, and `RVL-WBC-01` (Balance Board).
- **Modes 1A, 1B, 2 & 3 — Legacy HID Emulation:**
  - Dynamically switches USB descriptors and triggers clean USB re-enumeration:
    - **Mode 1A / 1B:** Standard Keyboard & Mouse / Multimedia control.
    - **Mode 2:** IR Lightgun / Gaming Mouse & Keyboard mode.
    - **Mode 3:** 4 Standard Generic USB HID Gamepads.

### Triple Mode-Switching & Control Methods
1. **Wiimote Button Combinations (Zero-Wiring Operation):**
   - Hold for $\approx 800\text{ ms}$ directly on any connected Wiimote:
     - `HOME + Down` $\rightarrow$ Toggle **Mode 1A / 1B**
     - `HOME + Left` $\rightarrow$ Switch to **Mode 2**
     - `HOME + Up` $\rightarrow$ Switch to **Mode 3**
     - `HOME + Right` $\rightarrow$ Switch to **Mode 4 (Android / Dolphin)**
     - `HOME + Plus + Minus` $\rightarrow$ **Toggle Wi-Fi Web Server ON/OFF**
2. **Optional Physical Pushbuttons:**
   - `SYNC` button (`GPIO 14`) and `MODE` button (`GPIO 15`) configured with internal pull-ups (completely optional—leave unwired if using a standalone Pico 2 W).
   - Holding `SYNC` for $5\text{ s}$ wakes the Wi-Fi Access Point back up if disabled.
3. **Password-Protected Wi-Fi Web Server & Live Test Dashboard:**
   - **Dual-Layer Security:** Protected at the Wi-Fi connection level via **WPA2-AES-PSK** and at the application level via **HTTP Basic Authentication** (customizable credentials stored in onboard Flash).
   - **Interference-Free Switch:** One-click *"Disable Wi-Fi"* button shuts down the $2.4\text{ GHz}$ AP so Bluetooth enjoys $100\%$ airtime during gameplay.
   - **Live Sensor Test Mode:** Works passively while a game runs or actively sends report-mode commands (`0x12` $\rightarrow$ `0x37` / `0x32`) when USB is idle:
     - Displays connected controller count (`0/4` to `4/4`), Bluetooth MAC (`BD_ADDR`), model type, and battery level.
     - Real-time **Wiimote** button hex mask, 3-axis accelerometer (`X, Y, Z`), and 2D HTML5 Canvas **IR camera dot tracker**.
     - Real-time **Wii Balance Board** 4-corner raw pressure sensors (*Top-Left, Top-Right, Bottom-Left, Bottom-Right*) and live **2D Center-of-Gravity (CoG) reticle**.
   - **Connection Troubleshooting Tools:**
     - *Permanent Sync* (reversed Pico MAC PIN for red `SYNC` button pairing—enables future 1-button reconnects) vs *Temporary Sync* (`1+2` pairing).
     - **Force Connect by MAC (`BD_ADDR`):** Directly pages a known stubborn Wiimote without waiting for a broadcast inquiry scan.
     - **Purge Bluetooth Link Keys:** Clears corrupted pairings stored in Flash in one click.

---

## 4. Requirements & Bill of Materials (BOM)

### Configuration A: Minimalist "Wii Connector" (With Existing Battery IR Bar)
If you already own a battery-powered IR sensor bar (like the user setup that inspired this project), **no soldering is required**:

| Qty | Component | Notes | Est. Cost |
| :---: | :--- | :--- | :---: |
| 1 | **Raspberry Pi Pico 2 W** | Must be the **W** (Wireless) model (`RP2350` + `CYW43439`). | ~7 EUR |
| 1 | **USB OTG Adapter / Cable** | Micro-USB to USB-C (for Android phones/tablets). | ~2 EUR |
| 1 | *Existing Battery IR Sensor Bar* | Only needed for pointer menus & IR-aiming games. | *Owned* |
| **Total** | | | **~9 EUR** |

### Configuration B: Full Standalone "DolphinBar DIY" (Integrated IR LEDs & Buttons)
For makers who want to build a complete, USB-powered infrared sensor bar + Bluetooth adapter in a single enclosure:

| Qty | Component | Specifications / Value | Purpose |
| :---: | :--- | :--- | :--- |
| 1 | **Raspberry Pi Pico 2 W** | `RP2350` + `CYW43439` | Main MCU, USB HID & BT Classic host |
| 4 or 6 | **940 nm IR LEDs** | $5\text{ mm}$, wide viewing angle ($\ge 40^\circ$), $V_F \approx 1.2\text{ V} - 1.35\text{ V}$, $I_F = 50\text{ mA}$ | Left & right infrared tracking clusters |
| 2 | **Current-Limiting Resistors** | $47\text{ }\Omega$ ($0.25\text{ W}$) for two series pairs of 2 IR LEDs on $5\text{ V}$ | Protects IR LEDs and limits current |
| 1 | **Logic-Level N-Channel MOSFET** | `2N7000`, `BS170`, or `AO3400` ($V_{GS(th)} < 2.5\text{ V}$) | Switches the $5\text{ V}$ IR LED rail from $3.3\text{ V}$ `GPIO 16` |
| 1 | **Gate Pull-Down Resistor** | $10\text{ k}\Omega$ ($0.25\text{ W}$) | Keeps IR LEDs off during MCU reset |
| 1 | **Gate Series Resistor** | $100\text{ }\Omega$ ($0.25\text{ W}$) | Limits gate ringing |
| 2 | **Tactile Pushbuttons** *(Optional)* | $6\text{ mm} \times 6\text{ mm}$ momentary NO | Physical `SYNC` (`GPIO 14`) & `MODE` (`GPIO 15`) |

---

## 5. Hardware & Electrical Schematics (Full DolphinBar Build)

### Why Drive the IR LEDs from `VBUS` ($5\text{ V}$) Instead of $3.3\text{ V}$?
Never power high-current infrared LEDs directly from the Pico's `3V3(OUT)` pin—doing so adds thermal stress and voltage ripple to the `CYW43439` wireless chip during Wi-Fi/Bluetooth peaks. Instead, tap the USB **`VBUS` ($5\text{ V}$)** pin (Pin 40) and switch the low side via an N-Channel MOSFET controlled by **`GPIO 16`**.

### Current Calculation for the IR Clusters
Using **4 wide-angle $940\text{ nm}$ IR LEDs** arranged as **2 parallel branches** (1 branch on the left end of the bar, 1 branch on the right end, spaced $18\text{ cm} - 22\text{ cm}$ apart), with **2 LEDs in series per branch**:

$$V_{\text{LED\_pair}} = 2 \times 1.25\text{ V} = 2.50\text{ V}$$

For a safe, bright continuous current of $I_{\text{branch}} \approx 50\text{ mA}$ from $V_{\text{BUS}} = 5.0\text{ V}$:

$$R = \frac{V_{\text{BUS}} - V_{\text{LED\_pair}}}{I_{\text{branch}}} = \frac{5.0\text{ V} - 2.5\text{ V}}{0.050\text{ A}} = 50\text{ }\Omega \implies \text{Use standard } 47\text{ }\Omega\text{ }(0.25\text{ W})$$

Total IR current drawn from USB `VBUS` is only $2 \times 53\text{ mA} \approx 106\text{ mA}$, well within smartphone USB OTG power budgets, and `GPIO 16` can turn the LEDs completely off in USB Suspend or when Mode 4 is idle!

### Complete Wiring Schematic (ASCII)

```text
                       RASPBERRY PI PICO 2 W
                    +-------------------------+
  USB OTG (Android) | [Micro-USB]             |
  ==================|                         |
                    |  Pin 40 (VBUS +5V) o----+------------------------+
                    |                         |                        |
   +---[BTN SYNC]---+--o GP14 (Pin 19)        |        LEFT CLUSTER    |    RIGHT CLUSTER
   |  (Optional)    |                         |       (2x 940nm IR)    |    (2x 940nm IR)
   |                |                         |            |           |         |
   +---[BTN MODE]---+--o GP15 (Pin 20)        |         [47 Ohm]       |      [47 Ohm]
   |  (Optional)    |                         |            |           |         |
   |                |                         |          (IR1)         |       (IR3)
  ===               |                         |            v           |         v
  GND (Pin 18/38)   |                         |          (IR2)         |       (IR4)
                    |                         |            v           |         v
                    |                         |            +-----+-----+---------+
                    |                         |                  |
                    |                         |                  | (Drain)
                    |    GP16 (Pin 21) o------+--[100 Ohm]--+--||  N-MOSFET (AO3400 / 2N7000)
                    |                         |             |  ||--+ (Source)
                    +-------------------------+             |      |
                                                          [10k]    |
                                                            |      |
                                                           ===    ===
                                                           GND    GND
```

### Pinout Summary Table

| Pico 2 W Pin | Physical Pin | Direction | Connected Component | Fallback if Unwired |
| :--- | :---: | :---: | :--- | :--- |
| `GPIO 14` | Pin 19 | Input (`Pull-Up`) | `SYNC` Button to `GND` (Short: BT Sync / $5\text{ s}$: Wi-Fi ON) | Reads steady HIGH (Safe) |
| `GPIO 15` | Pin 20 | Input (`Pull-Up`) | `MODE` Button to `GND` (Cycles Modes `1A` $\rightarrow$ `4`) | Reads steady HIGH (Safe) |
| `GPIO 16` | Pin 21 | Output (`3.3V`) | MOSFET Gate via $100\text{ }\Omega$ resistor (IR Bar Enable) | Driven HIGH when active |
| `VBUS` | Pin 40 | Power (`+5V`) | Anode feed for IR LED clusters | Unused in dongle-only build |
| `GND` | Pin 18 / 23 / 38 | Ground | Common ground for buttons & MOSFET Source | — |
| `UART0 TX/RX` | Pin 1 / Pin 2 | Debug *(Optional)* | $115200\text{ baud}$ serial logs (`stdio_uart`) | Unused in production |

---

## 6. Software Architecture & Modules

### Data Flow Overview

```text
+-------------------+    Bluetooth Classic     +---------------------------------------+
| Wiimote (-TR) #1  | <== L2CAP 0x11 / 0x13 ==>|                                       |
| + Nunchuk         |     (100 Hz Raw HID)     |        RASPBERRY PI PICO 2 W          |
+-------------------+                          |                                       |
         ...                                   |  +---------------------------------+  |   USB OTG (057e:0306)
+-------------------+    Bluetooth Classic     |  | bt_wiimote.c (BTstack Host)     |  |   4x Composite HID
| Wii Balance Board | <== L2CAP 0x11 / 0x13 ==>|  | - Reversed MAC PIN Pairing      |--+======================> Dolphin
| (Slot 4)          |                          |  | - Combo Sniffer (HOME + D-Pad)  |  |  usb_descriptors.c     (Android / PC)
+-------------------+                          |  | - Sensor Decoder & Forced MAC   |  |  (TinyUSB Mode 1..4)
                                               |  +----------------+----------------+  |
                                               |                   |                   |
                                               |                   v (25 Hz Decimated) |
                                               |  +---------------------------------+  |   WPA2 Wi-Fi AP
                                               |  | web_server.c (lwIP + DHCP)      |<~+~~~~~~~~~~~~~~~~~~~~~~> Browser
                                               |  | - HTTP Basic Auth               |  |  (Toggleable Radio)    192.168.4.1
                                               |  | - HTML5 Canvas IR & CoG Tester  |  |
                                               |  +---------------------------------+  |
                                               +---------------------------------------+
```

### Repository Structure & Module Roles

All dependencies—including the lightweight UDP DHCP server and `lwIP` configuration—are self-contained in the repository so you do not need external files from `pico-examples`:

```text
dolphinbar-diy/
├── CMakeLists.txt          # Build configuration for pico2_w (TinyUSB + BTstack + lwIP)
├── btstack_config.h        # Classic BR/EDR config: 4 HCI links, 10 L2CAP channels, Link Key NVM
├── tusb_config.h           # TinyUSB device config: 4 composite HID interfaces, 32-byte buffers
├── lwipopts.h              # lwIP TCP/IP stack config for threadsafe_background Wi-Fi AP mode
├── dolphinbar.h            # Shared data structures (4 controller slots, Flash config, prototypes)
├── usb_descriptors.c       # Mode 4 (057e:0306) & Modes 1-3 descriptors + dynamic re-enumeration
├── bt_wiimote.c            # L2CAP host, reverse-MAC PIN pairing, combos, Balance Board parser
├── web_server.c            # Password-protected HTTP server, REST API & HTML5/Canvas Test UI
├── main.c                  # Main event loop, optional GPIO buttons, XIP Flash persistence
└── dhcpserver/
    ├── dhcpserver.c        # Standalone UDP DHCP server assigning 192.168.4.16 .. 192.168.4.23
    └── dhcpserver.h        # DHCP lease structures and init/deinit prototypes
```


#### Detailed Role of Each Software Module
1. **`CMakeLists.txt` & Stack Headers (`btstack_config.h`, `tusb_config.h`):**
   - Links `pico_btstack_classic`, `pico_btstack_cyw43`, `pico_cyw43_arch_lwip_threadsafe_background`, and `tinyusb_device`.
   - Disables `stdio_usb` and routes debug output to `stdio_uart` so TinyUSB has exclusive ownership of the hardware USB controller.
2. **`usb_descriptors.c` (USB Spoofing & Composite HID):**
   - Implements the exact vendor-defined HID Report Descriptor covering Wiimote Output Reports (`0x11`–`0x1A`) and Input Reports (`0x20`–`0x37`) across **4 concurrent endpoints** (`0x81`–`0x84` IN / `0x01`–`0x04` OUT).
   - Forwards `tud_hid_set_report_cb` commands sent by Dolphin (LEDs, Rumble, IR camera initialization, EEPROM/Extension register reads) straight to the matching Bluetooth slot.
3. **`bt_wiimote.c` (Bluetooth Classic Host & Protocol Engine):**
   - Registers L2CAP services `0x0011` (`PSM_HID_CONTROL`) and `0x0013` (`PSM_HID_INTERRUPT`).
   - Prepends `0xA2` (`HID DATA | OUTPUT`) on the Interrupt channel for every outgoing report—a critical requirement so `RVL-CNT-01-TR` Wiimotes do not silently drop commands.
   - Automatically computes the 6-byte binary Bluetooth PIN: **reversed Pico 2 W `BD_ADDR`** during Permanent `SYNC` (storing the Pico's address inside the Wiimote EEPROM) or **reversed Wiimote `BD_ADDR`** during temporary `1+2` sync.
   - Sniffs button bitmasks on the fly to trigger `HOME + D-Pad` mode changes and decodes accelerometer, IR camera dots, and 16-bit Balance Board strain gauges for the Web Test Mode.
4. **`web_server.c` (Protected Web UI & Sensor Test Bench):**
   - Spawns a `WPA2-AES-PSK` Wi-Fi Access Point (`192.168.4.1`) with an embedded DHCP server and HTTP Basic Auth password verification.
   - Serves a responsive dark-mode HTML5 dashboard polling `/api/state` at $\approx 22\text{ Hz}$ (decimated from $100\text{ Hz}$ Bluetooth traffic to avoid $2.4\text{ GHz}$ congestion) with an interactive 2D `<canvas>` rendering IR pointer coordinates and the Balance Board Center of Gravity.
   - Exposes `/api/cmd` endpoints for mode switching, permanent/temporary sync, sensor test toggling (`0x37` / `0x32` reporting), forced MAC connection, BT link-key purging, and instant Wi-Fi shutdown.
5. **`main.c` (System Orchestrator & Non-Volatile Config):**
   - Persists the active mode, Wi-Fi state, SSID/passwords, and paired controller MAC addresses in the final sector of onboard QSPI Flash (`XIP_BASE + FLASH_CFG_OFFSET`).
   - Handles glitch-free USB re-enumeration (`tud_disconnect()` $\rightarrow$ $250\text{ ms}$ delay $\rightarrow$ `tud_connect()`) whenever the operating mode changes, and polls the optional `SYNC`/`MODE` GPIOs.

---

## 7. Network Stack Configuration (`lwipopts.h`)

When compiling `pico_cyw43_arch_lwip_threadsafe_background` via CMake, the Pico SDK expects an `lwipopts.h` header in the project include path (`${CMAKE_CURRENT_LIST_DIR}`). Our configuration is specifically tuned for the `RP2350`'s $520\text{ KB}$ SRAM, $\approx 22\text{ Hz}$ JSON telemetry polling, and clean Wi-Fi Access Point restarts (`SO_REUSE = 1`).

```c
// lwipopts.h
#ifndef _LWIPOPTS_H
#define _LWIPOPTS_H

// ============================================================================
// Core Architecture: Required for pico_cyw43_arch_lwip_threadsafe_background
// ============================================================================
#define NO_SYS                          1
#define LWIP_SOCKET                     0
#define LWIP_NETCONN                    0

// Must be 0 in threadsafe_background mode (libc malloc is not IRQ-safe)
#define MEM_LIBC_MALLOC                 0
#define MEMP_MEM_MALLOC                 0

// ============================================================================
// Memory & Buffer Sizing (Tuned for RP2350 520 KB SRAM + 22 Hz HTTP Polling)
// ============================================================================
#define MEM_ALIGNMENT                   4
#define MEM_SIZE                        16384
#define MEMP_NUM_PBUF                   24
#define PBUF_POOL_SIZE                  24
#define MEMP_NUM_ARP_QUEUE              10
#define MEMP_NUM_UDP_PCB                6
#define MEMP_NUM_TCP_PCB                8
#define MEMP_NUM_TCP_PCB_LISTEN         4
#define MEMP_NUM_TCP_SEG                32
#define MEMP_NUM_SYS_TIMEOUT            (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 2)

// ============================================================================
// Protocol Support (IPv4, ARP, ICMP, UDP for DHCP Server, TCP for Web UI)
// ============================================================================
#define LWIP_IPV4                       1
#define LWIP_IPV6                       0
#define LWIP_ARP                        1
#define LWIP_ETHERNET                   1
#define LWIP_ICMP                       1
#define LWIP_RAW                        1
#define LWIP_UDP                        1
#define LWIP_TCP                        1
#define LWIP_DNS                        1
#define LWIP_DHCP                       1

// Disable ARP/ACD checks to speed up local IP assignment
#define DHCP_DOES_ARP_CHECK             0
#define LWIP_DHCP_DOES_ACD_CHECK        0

// ============================================================================
// TCP Tuning & Fast Wi-Fi AP Restart Support
// ============================================================================
#define TCP_MSS                         1460
#define TCP_WND                         (8 * TCP_MSS)
#define TCP_SND_BUF                     (8 * TCP_MSS)
#define TCP_SND_QUEUELEN                ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))
#define TCP_LISTEN_BACKLOG              1

// Allows immediate port 80 re-binding when toggling Wi-Fi OFF -> ON
#define SO_REUSE                        1

// Fast checksum algorithm optimized for 32-bit ARM Cortex-M33
#define LWIP_CHKSUM_ALGORITHM           3

// ============================================================================
// Network Interface Callbacks
// ============================================================================
#define LWIP_NETIF_STATUS_CALLBACK      1
#define LWIP_NETIF_LINK_CALLBACK        1
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_TX_SINGLE_PBUF       1

// ============================================================================
// Diagnostics & Statistics (Disabled in Release for Minimal Overhead)
// ============================================================================
#ifndef NDEBUG
#define LWIP_DEBUG                      1
#define LWIP_STATS                      1
#define LWIP_STATS_DISPLAY              1
#else
#define LWIP_DEBUG                      0
#define LWIP_STATS                      0
#define LWIP_STATS_DISPLAY              0
#endif

#define ETHARP_DEBUG                    LWIP_DBG_OFF
#define NETIF_DEBUG                     LWIP_DBG_OFF
#define PBUF_DEBUG                      LWIP_DBG_OFF
#define API_LIB_DEBUG                   LWIP_DBG_OFF
#define API_MSG_DEBUG                   LWIP_DBG_OFF
#define SOCKETS_DEBUG                   LWIP_DBG_OFF
#define ICMP_DEBUG                      LWIP_DBG_OFF
#define INET_DEBUG                      LWIP_DBG_OFF
#define IP_DEBUG                        LWIP_DBG_OFF
#define IP_REASS_DEBUG                  LWIP_DBG_OFF
#define RAW_DEBUG                       LWIP_DBG_OFF
#define MEM_DEBUG                       LWIP_DBG_OFF
#define MEMP_DEBUG                      LWIP_DBG_OFF
#define SYS_DEBUG                       LWIP_DBG_OFF
#define TCP_DEBUG                       LWIP_DBG_OFF
#define TCP_INPUT_DEBUG                 LWIP_DBG_OFF
#define TCP_OUTPUT_DEBUG                LWIP_DBG_OFF
#define TCP_RTO_DEBUG                   LWIP_DBG_OFF
#define TCP_CWND_DEBUG                  LWIP_DBG_OFF
#define TCP_WND_DEBUG                   LWIP_DBG_OFF
#define TCP_FR_DEBUG                    LWIP_DBG_OFF
#define TCP_QLEN_DEBUG                  LWIP_DBG_OFF
#define TCP_RST_DEBUG                   LWIP_DBG_OFF
#define UDP_DEBUG                       LWIP_DBG_OFF
#define DHCP_DEBUG                      LWIP_DBG_OFF

#endif // _LWIPOPTS_H
```

### How CMake Detects `lwipopts.h`
No additional CMake target is needed. Because `${CMAKE_CURRENT_LIST_DIR}` is listed inside `target_include_directories(pico_dolphinbar PRIVATE ...)`, linking `pico_cyw43_arch_lwip_threadsafe_background` automatically compiles `lwIP` against your root `lwipopts.h` file.

---

## 8. Build, Flash & Getting Started

### Prerequisites
* **Raspberry Pi Pico SDK 2.1.0+** (required for `pico2_w` `RP2350` + Bluetooth Classic support)
* `cmake` ($\ge 3.22$), `arm-none-eabi-gcc`, and `ninja` or `make`

### 1. Compile the Firmware
```bash
git clone https://github.com/<your-username>/dolphinbar-diy.git
cd dolphinbar-diy
export PICO_SDK_PATH=/path/to/pico-sdk

cmake -B build -DPICO_BOARD=pico2_w
cmake --build build -j
```

### 2. Flash to the Pico 2 W
1. Hold down the **BOOTSEL** button on the Raspberry Pi Pico 2 W while plugging it into your computer via USB.
2. Copy `build/pico_dolphinbar.uf2` onto the mounted `RP2350` mass-storage drive.

### 3. Play on Android (Dolphin Emulator)
1. Turn on your battery-powered IR LED bar (or use Variant B's built-in IR LEDs) and place it above or below your phone/tablet/TV screen.
2. Plug the Pico 2 W into your Android phone using a **USB OTG adapter**.
3. Open **Dolphin Emulator** $\rightarrow$ accept the Android USB permission prompt for `Mayflash Wiimote PC Adapter` (`057e:0306`).
4. In Dolphin Controller Settings, set **Wii Remote 1** to **Emulated / Real Wii Remote (DolphinBar)** and enable **Continuous Scanning** (or pair beforehand via the Web UI).
5. Pair your Wiimote (+ Nunchuk) and Wii Balance Board, turn off the Pico's Wi-Fi AP via `HOME + Plus + Minus` to free the $2.4\text{ GHz}$ band, and launch ***Family Ski***!

---

## 9. Web Dashboard & Troubleshooting Tools

When Wi-Fi is active, the Pico 2 W broadcasts a secure Access Point:
* **Default SSID:** `Pico-DolphinBar`
* **Default WPA2 Password:** `DolphinBar2026`
* **Dashboard URL:** `http://192.168.4.1` (protected by HTTP Basic Auth, default password: `admin1234`)

### Built-in Diagnostic Capabilities
* **Active Controller Counter (`0/4` Slots):** Displays model type (`RVL-CNT-01` vs. Balance Board `RVL-WBC-01`), Bluetooth MAC address (`BD_ADDR`), battery level, and assigned USB HID interface.
* **Standalone Sensor Test Mode:** Toggles report mode `0x37` (Wiimote Buttons + 3-Axis Accelerometer + IR Camera + Nunchuk/Extension) and `0x32` (Balance Board 4-corner pressure sensors) even when Dolphin is not running.
* **Live 2D HTML5 Canvas:** Plots IR camera tracking dots in real time and renders the **Wii Balance Board Center of Gravity (CoG)** reticle from the Top-Right, Bottom-Right, Top-Left, and Bottom-Left load sensors.
* **Dual Pairing Modes:**
  * **Permanent Sync (Red `SYNC` Button):** Computes the binary PIN from the **reversed Pico 2 W MAC address**, storing the Pico in the Wiimote's EEPROM for one-click reconnects.
  * **Temporary Sync (`1 + 2` Buttons):** Computes the binary PIN from the **reversed Wiimote MAC address** for guest controllers.
* **Force MAC Connection & Key Purge:** Allows entering or selecting a known `BD_ADDR` to directly open L2CAP channels `0x11`/`0x13` on stubborn controllers without waiting for Bluetooth inquiry, or purging corrupted Link Keys from Flash.

---

## 10. Roadmap & Future Improvements

* [ ] **Wiimote Speaker Audio Streaming:** Support ADPCM audio reports (`0x14` / `0x18` / `0x19`) in Mode 4.
* [ ] **3D-Printable Enclosure (`STL` / `STEP`):** Snap-fit case holding the Pico 2 W, 2 tactile buttons, and dual $940\text{ nm}$ IR LED clusters at $20\text{ cm}$ spacing with IR-transparent acrylic windows.
* [ ] **Balance Board Calibration Tare & Weight Display (kg/lb):** Parse factory calibration blocks at register `0x04A40024` in the Web Test Mode to display calibrated weight in kilograms.
* [ ] **Web-Based Credential Editor & OTA UF2 Reboot:** Change Wi-Fi SSID, WPA2 passphrase, HTTP admin password, and reboot into `BOOTSEL` firmware update mode directly from the browser.
* [ ] **Auto IR Power-Save:** Automatically PWM-dim or shut off `GP16` when all Wiimotes disconnect or USB enters suspend.

---
---

## 11. Sources

- [Raspberry Pi Pico-series C/C++ SDK](https://pip.raspberrypi.com/documents/RP-009085-KB-raspberry-pi-pico-c-sdk.pdf)
- [Wi-Fi® and Bluetooth connectivity on Pico W-series devices](https://pip.raspberrypi.com/documents/RP-008257-DS-connecting-to-the-internet-with-pico-w.pdf)
- [GitHub - wasdwasd0105/USBPods-Pico2W: Transform your Raspberry Pi Pico 2 W into a USB to Bluetooth Audio Adapter. Support LDAC, AAC and Apple AAC-ELD](https://github.com/wasdwasd0105/PicoW-usb2bt-audio)
- [Wii U Pro Archives - Julian Löhr](https://www.julianloehr.de/tag/wii-u-pro/)
- [Setting Up The Dolphinbar On Garuda Linux · The Penguin of Darkness](https://penguinofdarkness.net/2023/12/19/setting-up-the-dolphinbar-on-garuda-linux.html)
- [Using Dolphinbar with Steam Deck : r/SteamDeck](https://www.reddit.com/r/SteamDeck/comments/tsfmkc/using_dolphinbar_with_steam_deck/)
