# Two-board wiring (S31 ↔ 32UE)

This is the permanent record of the wiring between the ESP32-S31-Function-CoreBoard-1 ("S31",
COM3 on BigBoy) and the ESP32-DevKitC-32UE ("32UE", COM4). Firmware and wiring must not drift
independently: if you change a pin in code, change this table in the same commit.

## Inter-board signals

| Signal | S31 J2 pin | S31 GPIO | Direction | 32UE GPIO |
|---|---|---|---|---|
| I2S BCLK | J2-13 | GPIO47 | S31 → 32UE | GPIO26 |
| I2S WS/LRCK | J2-14 | GPIO48 | S31 → 32UE | GPIO25 |
| I2S DATA | J2-15 | GPIO45 (S31 `dout`) | S31 → 32UE | GPIO22 (32UE `din`) |
| UART link | J2-17 | GPIO43 (S31 UART1 TX) | S31 → 32UE | GPIO16 (32UE UART2 RX) |
| UART link | J2-18 | GPIO44 (S31 UART1 RX) | 32UE → S31 | GPIO17 (32UE UART2 TX) |
| Signal ground | J2-1 or J2-2 (G) | — | shared | any GND |

Six wires. In words: **32UE GPIO16 goes to S31 GPIO43 (J2-17), and 32UE GPIO17 goes to S31
GPIO44 (J2-18)**. The UART is crossed (each TX to the other board's RX); the three I2S lines run
one way, S31 to 32UE; ground is shared. Link UART is 921600 baud, 8N1, on both sides.

### Where each column comes from

- **GPIO numbers: confirmed by code.** These are the pins the firmware actually drives:
  - S31: `firmware/s31/main/s31_config.h` (`S31_I2S_BCLK_GPIO` 47, `S31_I2S_WS_GPIO` 48,
    `S31_I2S_DATA_GPIO` 45, `S31_LINK_UART_PORT` 1, `S31_LINK_UART_TX_GPIO` 43,
    `S31_LINK_UART_RX_GPIO` 44, `S31_LINK_UART_BAUD` 921600), used by `audio_router.c`
    (`.dout`) and `link_uart.c` (`uart_set_pin`).
  - 32UE: `firmware/output/main/Kconfig.projbuild` defaults (`LARKBRIDGE_OUTPUT_I2S_BCLK_GPIO` 26,
    `..._I2S_WS_GPIO` 25, `..._I2S_DATA_GPIO` 22, `..._UART_RX_GPIO` 16, `..._UART_TX_GPIO` 17,
    `..._UART_BAUD` 921600), used by `output_audio.c` (`.din`) and `output_control.c`
    (`UART_NUM_2`, `uart_set_pin`). No `sdkconfig.defaults` overrides them.
- **S31 J2 pin positions: from this doc's original provisional pinout,** not yet checked against
  the delivered board.
- **Printed board labels: not recorded.** Neither board's silkscreen text near these pins has been
  photographed legibly (the 2026-11-24 H0 photo shows the jumpers but not the labels). Do not
  assume a label from a product page. Next time the harness is open, take close-up photos of both
  headers with pin 1 visible and add the printed label of each pin to the table above.

### Checking the link after rewiring

Boot both boards, then send `status` to each over its USB serial console. The link is good when:

- S31 status shows `"uart":{... "peer":true, "hello":true ...}`;
- 32UE status shows `"uart":{... "alive":true, "hello":true ...}`. On test images, `hb_rx` in
  the same object should also rise between two reads.

If neither side sees the other, the UART pair is most likely not crossed, or ground is missing.
If the link is up but there is no audio, check the three I2S wires.

Both boards use 3.3-V logic. Keep the I2S/UART harness short. Do not add level shifters unless the
delivered board documentation contradicts the 3.3-V interface.

Use keyed housings if the delivered headers permit them. Otherwise label both ends before assembly;
the suggested prototype colors are black=GND, blue=BCLK, green=WS, yellow=DATA, orange=S31-TX,
and white=S31-RX. Color is only an aid—the signal label and continuity result are authoritative.
Record connector type, contact/pigtail part number, color, and finished length as harness revision
`H1`. Start at 15 cm or shorter; shortening further is an H13 RF/electrical decision.

## Power

- During bench programming and first integration, power each board through its own programming USB
  connector. Join signal ground but leave the boards' 5-V header pins disconnected.
- After functional qualification, use one regulated 5-V supply sized for both boards and the LARK
  receiver; 5 V / 3 A is the prototype baseline.
- Split final 5 V and ground in a protected star harness. Do not power one board from the other
  board's 3.3-V regulator, and prevent either programming USB connector from back-feeding this rail.
- The S31 USB-A host port powers the LARK receiver and is limited to 500 mA.
- For a vehicle installation, the final supply needs a fuse, reverse-polarity protection, load-dump
  and transient protection, and ignition/power-loss qualification. A bench USB supply does not
  satisfy that gate.

## USB and antennas

- Connect the LARK USB-C receiver to the S31 USB-A host using a data-capable adapter.
- The S31 uses its onboard PCB antenna.
- Connect exactly one lead of the existing 2T2R motherboard antenna through the SparkFun pigtail to
  the 32UE's U.FL connector. Secure the unused antenna lead; never combine the two leads.
- Start qualification with the two Bluetooth antennas separated by the full pigtail length and
  Wi-Fi disabled. Compact only after logging RSSI, retries, and audio discontinuities.

## First-power rule

Before applying power, verify continuity for ground, absence of a 5-V-to-3.3-V short, UART
cross-over, and that neither I2S line is connected to `EN`, `BOOT`, or a power pin. First power each
board separately; join the signal harness only after both standalone firmware images boot.

With both boards and USB cables disconnected, use these initial meter gates:

- each intended end-to-end signal and ground connection is below 1 ohm after subtracting lead
  resistance;
- every signal-to-adjacent-signal, signal-to-5 V, and 5 V-to-3.3 V check is above 1 megaohm after
  the reading settles;
- UART is crossed TX-to-RX, while I2S is one-way S31-to-output;
- no 5 V header connection exists during the two-USB bench topology.

If board protection components prevent a resistance reading from meeting the open-circuit number,
stop and reconcile the delivered schematic rather than waiving the check. Photograph both header
orientations and mark pin 1; online product photos are not wiring evidence.
