"""DaiBee board: single source of truth for parts and connections.

gen_sch.py builds the KiCad schematic from this file and gen_pcb.py builds the
board, so both always describe the same circuit. check_netlist.py exports the
netlist from the generated schematic and compares it with NETS below.

Circuit summary
---------------
* ESP32-C6-MINI-1-N4 (Zigbee router; Wi-Fi and BLE stay off). Chosen over the
  ESP32-H2-MINI-1 because JLCPCB had no H2 modules in stock (Dec 2026). The
  footprint is identical, so an H2 board would only need other GPIO numbers.
  Firmware: sdkconfig.board-c6 (S21 RX=IO14, TX=IO18, inverted, BOOT=IO9).
* Power: S21 pin 4 (12-14 V, default) or pin 1 (5 V, solder jumper JP1), or
  USB-C VBUS, OR-ed by Schottky diodes into a TPS54202H buck (4.5-28 V -> 3.3 V).
* S21 interface as on Faikout: two N-MOSFETs, open drain, inverting.
    RX: S21 pin 2 -> Q1 gate (pull-up to 3.3 V through a diode, so a unit that
        drives 5 V can't back-feed 3.3 V) -> drain to IO10 with pull-up.
    TX: IO11 -> Q2 gate (pull-down keeps the line idle during boot) -> drain to
        S21 pin 3 with pull-up to S21 pin 1 (5 V). R17 (to 3.3 V) is a spare
        footprint for units without 5 V on pin 1.
* USB-C to the C6's built-in USB-Serial/JTAG (IO12/IO13) for flashing and logs.
"""

# Footprint libraries: KiCad 7 standard libraries plus Espressif's official one.
FP_ESP = "Espressif:ESP32-C6-MINI-1"

R0402 = "Resistor_SMD:R_0402_1005Metric"
C0402 = "Capacitor_SMD:C_0402_1005Metric"
C0603 = "Capacitor_SMD:C_0603_1608Metric"
C0805 = "Capacitor_SMD:C_0805_2012Metric"


def part(ref, symbol, footprint, value, pins, lcsc="", mpn="", dnp=False, note=""):
    return dict(ref=ref, symbol=symbol, footprint=footprint, value=value,
                pins=pins, lcsc=lcsc, mpn=mpn, dnp=dnp, note=note)


def R(ref, value, a, b, lcsc, mpn, dnp=False, note=""):
    return part(ref, "Device:R", R0402, value, {"1": a, "2": b}, lcsc, mpn, dnp, note)


def C(ref, value, a, b, fp, lcsc, mpn, note=""):
    return part(ref, "Device:C", fp, value, {"1": a, "2": b}, lcsc, mpn, note=note)


# ESP32-C6-MINI-1 pins (datasheet table 3-1). None = not connected.
ESP_PINS = {
    "1": "GND", "2": "GND", "3": "+3V3", "4": None, "5": None, "6": None,
    "7": None, "8": "EN", "9": None, "10": None, "11": "GND", "12": None,
    "13": None, "14": "GND", "15": "LED_STAT", "16": None, "17": "USB_DM",
    "18": "USB_DP", "19": "ESP_RXD", "20": "IO15", "21": None, "22": "IO8",
    "23": "IO9", "24": "ESP_TXD", "25": None, "26": None, "27": None,
    "28": None, "29": None, "30": "U0RXD", "31": "U0TXD", "32": None,
    "33": None, "34": None, "35": None,
}
ESP_PINS.update({str(n): "GND" for n in range(36, 54)})

PARTS = [
    # --- MCU ---------------------------------------------------------------
    part("U1", "DaiBee:ESP32-C6-MINI-1", FP_ESP, "ESP32-C6-MINI-1-N4", ESP_PINS,
         "C5736265", "ESP32-C6-MINI-1-N4",
         note="ESP32-C6-MINI-1-H4 (C6553337) is a drop-in alternative"),
    C("C1", "10uF", "+3V3", "GND", C0805, "C15850", "CL21A106KAYNNNE"),
    C("C2", "100nF", "+3V3", "GND", C0402, "C1525", "CL05B104KO5NNNC"),
    R("R1", "10k", "+3V3", "EN", "C25744", "0402WGF1002TCE"),
    C("C3", "1uF", "EN", "GND", C0402, "C52923", "CL05A105KA5NQNC"),
    R("R2", "10k", "+3V3", "IO9", "C25744", "0402WGF1002TCE"),
    part("SW1", "Switch:SW_Push", "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A",
         "BOOT", {"1": "IO9", "2": "GND"}, "C318884", "TS-1187A-B-A-B",
         note="BOOT / pair / factory reset (hold 5 s)"),
    R("R3", "10k", "+3V3", "IO8", "C25744", "0402WGF1002TCE"),
    R("R4", "10k", "+3V3", "IO15", "C25744", "0402WGF1002TCE"),
    # --- LEDs --------------------------------------------------------------
    R("R5", "1k", "+3V3", "LED_PWR_A", "C11702", "0402WGF1001TCE"),
    part("D6", "Device:LED", "LED_SMD:LED_0603_1608Metric", "PWR",
         {"1": "GND", "2": "LED_PWR_A"}, "C2286", "KT-0603R"),
    R("R6", "1k", "LED_STAT", "LED_STAT_A", "C11702", "0402WGF1001TCE"),
    part("D7", "Device:LED", "LED_SMD:LED_0603_1608Metric", "STATUS",
         {"1": "GND", "2": "LED_STAT_A"}, "C2286", "KT-0603R",
         note="IO6, for future firmware use"),
    # --- USB-C -------------------------------------------------------------
    part("J2", "Connector:USB_C_Receptacle_USB2.0_16P",
         "Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12", "USB-C",
         {"A1": "GND", "A12": "GND", "B1": "GND", "B12": "GND",
          "A4": "VBUS", "A9": "VBUS", "B4": "VBUS", "B9": "VBUS",
          "A5": "CC1", "B5": "CC2", "A6": "USB_DP", "B6": "USB_DP",
          "A7": "USB_DM", "B7": "USB_DM", "A8": None, "B8": None, "S1": "GND"},
         "C165948", "TYPE-C-31-M-12"),
    R("R7", "5.1k", "CC1", "GND", "C25905", "0402WGF5101TCE"),
    R("R8", "5.1k", "CC2", "GND", "C25905", "0402WGF5101TCE"),
    part("D2", "Device:D_Schottky", "Diode_SMD:D_SOD-123", "B5819W",
         {"1": "VIN", "2": "VBUS"}, "C8598", "B5819W SL"),
    # --- S21 connector and power selection ---------------------------------
    part("J1", "Connector_Generic:Conn_01x05",
         "Connector_JST:JST_EH_S5B-EH_1x05_P2.50mm_Horizontal", "S21",
         {"1": "S21_5V", "2": "S21_TX", "3": "S21_RX", "4": "S21_12V", "5": "GND"},
         "C265103", "S5B-EH(LF)(SN)",
         note="Through-hole; 1:1 cable to the unit's CN_S21"),
    part("JP1", "Jumper:SolderJumper_3_Bridged12",
         "Jumper:SolderJumper-3_P1.3mm_Bridged12_RoundedPad1.0x1.5mm_NumberLabels",
         "PWR SEL", {"1": "S21_12V", "2": "VSEL", "3": "S21_5V"},
         note="1-2 (default) = pin 4 12 V, cut and bridge 2-3 = pin 1 5 V"),
    part("D1", "Device:D_Schottky", "Diode_SMD:D_SOD-123", "B5819W",
         {"1": "VIN", "2": "VSEL"}, "C8598", "B5819W SL"),
    # --- Buck 3.3 V --------------------------------------------------------
    part("U2", "DaiBee:TPS54202H", "Package_TO_SOT_SMD:TSOT-23-6", "TPS54202H",
         {"1": "GND", "2": "SW", "3": "VIN", "4": "FB", "5": "BUCK_EN", "6": "BST"},
         "C527684", "TPS54202HDDCR"),
    C("C4", "10uF", "VIN", "GND", C0805, "C15850", "CL21A106KAYNNNE"),
    C("C5", "100nF", "VIN", "GND", C0603, "C14663", "CC0603KRX7R9BB104"),
    R("R9", "510k", "VIN", "BUCK_EN", "C11616", "0402WGF5103TCE"),
    C("C6", "100nF", "BST", "SW", C0603, "C14663", "CC0603KRX7R9BB104"),
    part("L1", "Device:L", "Inductor_SMD:L_Sunlord_SWPA4020S", "10uH",
         {"1": "SW", "2": "+3V3"}, "C135263", "SMNR4020-10UH",
         note="4x4x2 mm shielded, 1.6 A"),
    C("C7", "22uF", "+3V3", "GND", C0805, "C45783", "CL21A226MAQNNNE"),
    C("C8", "22uF", "+3V3", "GND", C0805, "C45783", "CL21A226MAQNNNE"),
    R("R10", "100k", "+3V3", "FB", "C25741", "0402WGF1003TCE"),
    R("R11", "22k", "FB", "GND", "C25768", "0402WGF2202TCE",
      note="0.596 V * (1 + 100k/22k) = 3.30 V"),
    # --- S21 RX: aircon pin 2 -> IO10 --------------------------------------
    part("D4", "Device:D_Zener", "Diode_SMD:D_SOD-523", "ESD 5V",
         {"1": "S21_TX", "2": "GND"}, "C136171", "LESD5Z5.0T1G"),
    R("R12", "10k", "+3V3", "PU_D", "C25744", "0402WGF1002TCE"),
    part("D3", "Device:D", "Diode_SMD:D_SOD-323", "1N4148WS",
         {"1": "S21_TX", "2": "PU_D"}, "C2128", "1N4148WS"),
    R("R13", "1k", "S21_TX", "Q1_G", "C11702", "0402WGF1001TCE"),
    part("Q1", "Transistor_FET:BSS138", "Package_TO_SOT_SMD:SOT-23", "BSS138",
         {"1": "Q1_G", "2": "GND", "3": "ESP_RXD"}, "C78284", "BSS138"),
    R("R14", "10k", "+3V3", "ESP_RXD", "C25744", "0402WGF1002TCE"),
    # --- S21 TX: IO11 -> aircon pin 3 --------------------------------------
    part("Q2", "Transistor_FET:BSS138", "Package_TO_SOT_SMD:SOT-23", "BSS138",
         {"1": "ESP_TXD", "2": "GND", "3": "S21_RX"}, "C78284", "BSS138"),
    R("R15", "10k", "ESP_TXD", "GND", "C25744", "0402WGF1002TCE"),
    R("R16", "10k", "S21_5V", "S21_RX", "C25744", "0402WGF1002TCE"),
    R("R17", "10k", "+3V3", "S21_RX", "C25744", "0402WGF1002TCE", dnp=True,
      note="Fit only if the unit has no 5 V on S21 pin 1"),
    part("D5", "Device:D_Zener", "Diode_SMD:D_SOD-523", "ESD 5V",
         {"1": "S21_RX", "2": "GND"}, "C136171", "LESD5Z5.0T1G"),
    # --- Test pads ---------------------------------------------------------
    part("TP1", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.0mm", "TX0", {"1": "U0TXD"}),
    part("TP2", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.0mm", "RX0", {"1": "U0RXD"}),
    part("TP3", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.0mm", "GND", {"1": "GND"}),
    part("TP4", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.0mm", "3V3", {"1": "+3V3"}),
    part("TP5", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.0mm", "EN", {"1": "EN"}),
]


def nets():
    """Net name -> sorted list of (ref, pin)."""
    out = {}
    for p in PARTS:
        for pin, net in p["pins"].items():
            if net:
                out.setdefault(net, []).append((p["ref"], pin))
    return {k: sorted(v) for k, v in out.items()}


NETS = nets()

if __name__ == "__main__":
    for n, conns in sorted(NETS.items()):
        print(f"{n:12s} {len(conns):3d}  " + " ".join(f"{r}.{p}" for r, p in conns))
    single = [n for n, c in NETS.items() if len(c) < 2]
    print("single-pin nets:", single)
