# Desktop / battery case: concept for the decision (TODO 91)

Draft 2026-12-25 for the talk on 2026-12-26. Our own design in build123d (like `3dprint/case_minimal.py`), CERN-OHL-P; ideas from a user's desk case, no geometry taken. Board dimensions: [heltec-v4-dimensions.md](heltec-v4-dimensions.md). All outer sizes are **estimates** from part sizes plus 2 mm walls and 1 mm clearances; they firm up once the open measurements (u.FL, battery plug, GNSS module) are taken.

## What goes in

| Part | Size (mm) | Note |
|---|---|---|
| Heltec V4 | 51.7 × 25.4 × 10.7 (15.6 with the header pins) | display to the front |
| 18650 cell | Ø18.5 × 65 (protected cells up to ~69) | in a printed cradle with sprung contacts, or a cell with solder tabs; to the V4's SH1.25 battery plug through the switch |
| Slide switch | ~9 × 4 × 4, lever 4 mm | in the battery lead |
| Heltec GNSS module | ~25 × 25 × 8 (placeholder, to measure) | on the V4's FPC connector, patch antenna facing up |
| BME280 module | 15 × 11 × 3 | **its own vented chamber, outside the electronics' warm air** |
| 868 MHz antenna | SMA bulkhead on top, u.FL pigtail | the LoRa u.FL opposite the USB-C |

**Why the BME280 needs its own chamber:** pressure is not affected by warmth, temperature and humidity are. The V4 with Wi-Fi warms its box by several kelvin (measured in the minimal case: the reason it has two chambers). In a desk case the BME280 then gives a correct pressure and, in its chamber, a usable room temperature; outdoors a radiation shield is still needed.

**Running time (estimate, to measure):** the V4 with Wi-Fi and the receiver on draws roughly 100-150 mA, so one 3000 mAh cell lasts about a day, two cells about two days. That makes it a **desk unit with a built-in UPS / for taking along**, not an off-grid station (that is the LoRaWAN low-power mode or the V4 Full with solar).

## Three variants

### A · Desk block, one cell behind the board (closest to the user's case)
- Board standing upright, display and buttons in the front panel, USB-C at the side.
- 18650 lying crosswise behind the board, switch at the side next to the USB-C.
- GNSS bay on top above the board (patch under a thin lid), SMA antenna on top.
- BME280 in a vented "ear" at the side opposite the USB-C, separated by a double wall with an air gap, its louvres open to the side and down.
- **About 80 × 45 × 40 mm** (W × D × H, without antenna). Compact, stands by itself, one cell.

### B · Desk block, two cells (longer running time)
- As A, the two cells side by side behind the board (or one above the other).
- **About 80 × 60 × 45 mm.** About two days on battery.

### C · Flat, LiPo pouch instead of 18650
- Board lying, display on top, an 803048 LiPo (~30 × 48 × 8, 1000-1500 mAh) underneath, GNSS beside it.
- **About 75 × 45 × 25 mm**, pocket-sized; about 8-12 h on battery.
- BME280 in a vented end chamber.

**Recommendation:** **A**, with the cradle long enough for a protected cell, and a second bottom part with room for two cells (B) from the same source (one parameter), as the user's case does with its two back covers. C only if pocket size matters more than running time.

## Open before drawing
1. Measure on a real V4: u.FL positions, battery plug position and direction, height of the GNSS module on its FPC, along-board screw spacing.
2. Decide: cradle with sprung contacts (no soldering) or cell with tabs (spot-welded / bought with tabs).
3. Test print of the BME280 ear: compare its temperature with a reference next to the case (warmth from the board, the cell while charging).
