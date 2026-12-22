# Flashing from macOS

Do **not** copy the `.bin` with Finder. The FNIRSI bootloader assembles the image from data blocks in the order they
arrive, whatever their address, so any extra file macOS writes (`.fseventsd`, `._*`) can end up inside the firmware.

1. Build the mount blocker once: `clang -o nomount nomount.c -framework CoreFoundation -framework DiskArbitration`
   and start it for the session: `./nomount 3600 &` (macOS then leaves new USB drives unmounted).
2. Power the scope off, hold the wheel (OK) and press Power: it shows up as the `DSO-510` update drive.
3. `sudo python3 wgraj.py ../../fw/build/APP_DSO-510_app.bin -w`

`wgraj.py` checks that the drive is a DSO-510 in update mode, writes one root-directory sector and then the file's
data in order to the raw device, and waits for the bootloader to restart into the new firmware. Without `-w` it only
checks. Messages are in Polish.
