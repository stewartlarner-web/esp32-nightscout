# Nightscout monitor case – 2.8" ESP32-32E (E32R28T)

For the Waveshare ESP32-S3 2.8" board, use the case in [`waveshare-s3/`](waveshare-s3/README.md) instead.

Two parts. The back is a wedge, so the monitor stands on its own, leaning back 18° like a bedside clock.
Overall size: about 105 mm wide × 66 mm tall × 58 mm deep.

| File | Print orientation (as exported) |
|---|---|
| `case_bezel.stl` | Front face down, posts up. ~25 min. |
| `case_body.stl` | Standing on its base. No supports needed. ~2.5 h. |

**Print settings:** PLA or PETG, 0.2 mm layers, 3 walls, 15–20 % infill, **no supports**.
Black or dark grey bezel looks best around the screen.

> **Print the bezel first** and offer it up to the board before printing the body.
> The screen window was moved 2.2 mm (towards the speaker end) after a test print showed the panel's edge on the USB side.

## Screws
- **Board → bezel:** 4 × M2.5 × 6 mm or M3 × 6 mm self-tapping (pan head), through the board's corner holes from the back.
- **Bezel → body:** 4 × M3 × 10 mm countersunk self-tapping, from the front.

## Assembly
1. Put the speaker (20 × 30 mm cavity type) into the bay at the right-hand end of the body (looking at the front), sliding it in from the front between the rails, face against the grille. A bit of double-sided tape keeps it still. Plug it into the board's speaker socket.
2. Screw the board to the back of the bezel – screen facing the window, USB-C socket at the left-hand end (looking at the front).
3. Plug the USB-C cable in through the slot on the left side of the body first, then fit the board + bezel into the front of the body (the slot is open at the front so the plug slides in).
4. Screw the bezel to the body with the 4 countersunk screws.
5. If the picture is upside down, tick **Turn screen upside down** on the settings page.

## Tips
- Stick 2–4 small rubber bumper feet under the base so it doesn't slide when you tap the screen.
- The wedge is hollow; a few coins taped inside near the bottom-back make it more stable if needed.
