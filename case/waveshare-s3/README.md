# Nightscout monitor case – Waveshare ESP32-S3-Touch-LCD-2.8

For the Waveshare ESP32-S3 2.8" board. The case for the original ESP32-32E board is one folder up.

Same idea as the first case: a wedge that leans back 18° like a bedside clock, USB on the left and the speaker on the right (looking at the front).
Overall size: about 97 mm wide × 64 mm tall × 57 mm deep.

Measurements come from Waveshare's drawing and 3D model of the board, and the parts were checked against that model for clashes. It hasn't been printed yet, so **print the bezel and one clamp bar first** and try them on the board before printing the body.

| File | How many | Print orientation (as exported) |
|---|---|---|
| `case_bezel.stl` | 1 | Front face down, posts up |
| `case_clamp_bar.stl` | 2 | Flat |
| `case_body.stl` | 1 | Open front face down. The sloping back is about 43°, so no supports are needed. |

**Print settings:** PLA or PETG, 0.2 mm layers, 3 walls, 15–20 % infill, no supports. A black or dark grey bezel looks best around the screen.

## How it holds the board
The board's glass front is bigger than its circuit board and has no holes. So the glass sits in a recess on the back of the bezel, and two clamp bars across the back of the board press it forward. The bars rest on the four standoffs on the back of the board and screw into four posts on the bezel. Waveshare's drawing shows the standoffs fitted and sticking out 4 mm behind the circuit board. If yours has none, fit four M2.5 standoffs that stick out 4 mm.

## Screws
- **Clamp bars → bezel posts:** 4 × M2.5 × 10 mm self-tapping (pan head).
- **Clamp bars → board standoffs (optional):** 4 × M2.5 × 5 mm machine screws. The bars clamp the board without these, but they stop it shifting. Check which thread your board's standoffs take before buying them.
- **Bezel → body:** 4 × M3 × 10 mm countersunk self-tapping, from the front.

## Assembly
1. Put the speaker (the 20 × 30 mm one that comes with the board) against the grille at the right-hand end of the body, between the two guides. A bit of double-sided tape keeps it still.
2. Lay the bezel face down. Put the board in the recess, screen down. The USB-C socket goes at the left-hand end as seen from the front, which is the right-hand end while the bezel lies face down.
3. Lay both clamp bars across the back of the board, over the standoffs, and screw them to the bezel posts. Tighten just until the board stops moving; the bars squeeze it by about 0.2 mm.
4. Plug in the speaker and the USB-C cable. Pass the cable out through the slot on the left side of the body (the slot is open at the front, so the plug slides in), then fit the bezel onto the body.
5. Screw the bezel to the body with the 4 countersunk screws.
6. If the picture is upside down, tick **Turn screen upside down** on the settings page.

The side buttons (BOOT, RESET, power) end up inside the case facing down. You don't need them in normal use. Uploading over USB works without them; if an upload won't start, take the bezel off and hold BOOT while plugging in.

## Changing it
`make_case.py` builds all three STLs (needs `pip install cadquery shapely`). The main sizes are at the top of the file.
