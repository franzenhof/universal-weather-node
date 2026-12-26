# Heltec WiFi LoRa 32 V4: dimensions for enclosures (TODO 91)

Read off the mechanical drawing in Heltec's *WiFi LoRa 32 V4.3.1 Datasheet*, chapter 4 *Dimensions*, page 15 (Rev 1.4, document version V4.3.1 of 2026-06-16): https://s.heltec.cn/download/WiFi_LoRa_32_V4/datasheet/WiFi_LoRa_32_V4.3.1_Datasheet.pdf. Numbers are taken from the drawing labels; where it is not clear what a label spans, it says so - **measure those with a caliper on a real board before drawing**. Heltec's product page gives the overall size as 51.7 × 25.4 × 10.7 mm.

## Top view (display side)

| What | mm | Note |
|---|---|---|
| Board length × width | **51.69 × 25.40** | USB-C end square, antenna end with two 3.81 × 45° chamfers |
| Pin headers | 2 rows, pitch **2.54**, rows **22.86** apart (centre to centre) | first to last pin of a row **43.18** = 17 pitches → 18 pins per row |
| Header span incl. pads | 47.88 | from the drawing, label above the pin row |
| USB-C end to pin 1 | **3.43** | from Heltec's V4 STEP model (as in `3dprint/case_minimal.py`); then 51.69 − 3.43 − 43.18 = 5.08 from the last pin to the antenna end |
| 4.79 (label at the USB end) | 4.79 | PRG button centre from the long edge - matches the STEP model (`case_minimal.py`: PRG 3.43 / 4.79) |
| 3.81 (label at the antenna end) | 3.81 | the chamfers' size (3.81 × 45°) |
| USB-C receptacle width | **8.94**, centred on the board width | |
| PRG / RST buttons | 15.81 apart (across the board), either side of the USB-C | |
| OLED window (glass, visible) | **22.00 × 11.40** | |
| Display module | about **33.00 × 18.60** | labels 33.00 (along) / 18.60 (across); which outline they span is not clear - measure |
| Display screws | 4 × Ø1.90 holes | 14.00 apart across the board; 15.00 / 11.10 in the bottom view - measure the along-board spacing |

## Side view (heights over the PCB top, from the drawing)

| Label | mm | Probably |
|---|---|---|
| 2.52 | 2.52 | USB-C / button height |
| 5.50 | 5.50 | display module top |
| 7.10 | 7.10 | display incl. bracket / u.FL |
| 10.70 | **10.70** | overall height without the header pins (matches Heltec's 10.7 mm) |
| 15.60 | 15.60 | including the header pins below the board |

The side-view labels are not tied to a named feature in the drawing; the "probably" column is our reading.

## Bottom view

- Two small connectors at the USB-C end (battery SH1.25 and the second one), offsets 4.20 / 4.33 from the drawing.
- An FPC connector (GNSS module) on the bottom near the antenna end, about 14 mm long (label 14.00 across the board).
- Bottom chamfers 2.16 × 45° at the USB-C end.

## Not on the drawing (to measure)

The two u.FL sockets (the LoRa one at the antenna end opposite the USB-C, the 2.4 GHz one), the battery connector's exact position and plug direction, the height of the Heltec GNSS module stacked on the FPC.

## Published V4 cases to compare (ideas only, check each licence; we draw our own)

- MakerWorld *Heltec V4 Case 2x18650 - Switch - GPS - Bluetooth*: https://makerworld.com/models/2333669 - two protected 18650 bays, GPS bay, power switch.
- Printables *Compact case for Heltec v4 GPS Meshtastic node*: https://printables.com/model/1462479 - outer 74 × 44 × 21.7 mm with the Heltec GPS set and an 803048 LiPo.
- Meshtastic's list of Heltec enclosures: https://meshtastic.org/docs/community/enclosures/heltec-enclosures
- The user's desk case (Thingiverse thing:6670707, V3, CC BY-SA, STL only): ideas only.

For scale: an 18650 cell is Ø18.4 × 65 mm (protected cells up to ~69 mm), so a one-cell desk case is at least about 70 mm long on the cell axis.
