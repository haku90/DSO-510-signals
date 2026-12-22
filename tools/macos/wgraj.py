#!/usr/bin/env python3
"""Wgrywa firmware na FNIRSI DSO-510 w trybie aktualizacji (macOS).

  python3 wgraj.py PLIK.bin           tylko sprawdza plik
  sudo python3 wgraj.py PLIK.bin -w   wgrywa

Bootloader składa obraz z bloków danych w kolejności, w jakiej przychodzą, dlatego nie można kopiować Finderem.
Skrypt pisze na surowe urządzenie: jeden sektor katalogu głównego, potem dane pliku po kolei. Nic więcej.
"""
import fcntl, os, re, struct, subprocess, sys, time
SEC, ROOT, DATA, APP = 2048, 8, 17, 0x08007000   # katalog: 0x4000, pierwszy zapisywalny klaster (3): 0x8800
MAX = 0x45480                                    # rozmiar oryginalnej aplikacji FNIRSI V2.0.5

def die(m): sys.exit("BŁĄD: " + m)

def check_image(d):
    if not 4096 <= len(d) <= MAX or len(d) % 4: die(f"zły rozmiar pliku: {len(d)}")
    sp, rst = struct.unpack("<2I", d[:8])
    if not (0x20000000 < sp <= 0x20038000 and rst & 1 and APP < rst < APP + len(d)): die("to nie jest obraz dla DSO-510")

def plan(root, img):
    """Lista zapisów (sektor, 2048 bajtów) albo błąd, jeśli dysk nie wygląda jak DSO-510 w trybie aktualizacji."""
    seen = f"(katalog: {bytes(root[:80])!r})"          # wpis 0: READY.TXT, wpis 1: etykieta
    if root[32:39] != b"DSO-510" or root[43] != 0x08: die("etykieta dysku to nie DSO-510 " + seen)
    if root[8:11] != b"TXT" or root[:5].upper() != b"READY": die("bootloader nie zgłasza gotowości " + seen)
    if any(root[64:]): die("na dysku jest już inny plik " + seen)
    e = bytearray(32)
    e[0:11] = b"APPDSO51BIN"; e[11] = 0x20       # nazwa nie może być liczbą szesnastkową (to byłby adres)
    struct.pack_into("<HHHI", e, 22, 0x6000, 0x5D95, 3, len(img))
    out = [(ROOT, bytes(root[:64]) + bytes(e) + bytes(SEC - 96))]
    for i in range(0, len(img), SEC): out.append((DATA + i // SEC, img[i:i + SEC].ljust(SEC, b"\xff")))
    return out

def find_disk():
    t = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-n", "AT32 Mass Storage", "-l", "-w0"], capture_output=True, text=True).stdout
    if "Msc iap" not in t: die("nie widzę DSO-510 w trybie aktualizacji (wyłącz, trzymaj kółko OK i naciśnij Power)")
    n = set(re.findall(r'"BSD Name" = "(disk\d+)"', t))
    if len(n) != 1: die(f"nie mogę jednoznacznie wskazać dysku: {n}")
    return n.pop()

def main():
    a = [x for x in sys.argv[1:] if x != "-w"]
    if len(a) != 1: sys.exit(__doc__)
    img = open(a[0], "rb").read(); check_image(img)
    disk = find_disk(); raw = "/dev/r" + disk
    print(f"Plik: {os.path.basename(a[0])}, {len(img)} bajtów, obraz poprawny\nUrządzenie: DSO-510 w trybie aktualizacji, {raw}")
    if "-w" not in sys.argv: print("Tylko sprawdzenie, nic nie zapisano."); return
    if subprocess.run(f"mount | grep -q '^/dev/{disk} '", shell=True).returncode == 0: die("dysk jest zamontowany; odmontuj: diskutil unmount /dev/" + disk)
    guard = subprocess.Popen([os.path.join(os.path.dirname(os.path.abspath(__file__)), "nomount"), "60"], stdout=subprocess.DEVNULL)
    try:
        time.sleep(1)
        fd = os.open(raw, os.O_RDWR)
        bs = struct.unpack("I", fcntl.ioctl(fd, 0x40046418, b"\0" * 4))[0]      # DKIOCGETBLOCKSIZE
        if bs != SEC: die(f"nieoczekiwany rozmiar sektora {bs}")
        if os.pread(fd, SEC, 0)[3:11] != b"MSDOS5.0": die("nieoczekiwany sektor startowy")
        w = plan(os.pread(fd, SEC, ROOT * SEC), img)
        for k, (s, d) in enumerate(w):
            try:
                if os.pwrite(fd, d, s * SEC) != SEC: die(f"niepełny zapis sektora {s}")
            except OSError as x:
                if k == len(w) - 1: print("(urządzenie odłączyło się przy ostatnim bloku, to normalne)"); break
                die(f"zapis przerwany przy bloku {k}/{len(w)}: {x}. Wejdź ponownie w tryb aktualizacji i powtórz.")
            print(f"\rZapis {k + 1}/{len(w)}", end="", flush=True)
        print()
        try: os.close(fd)
        except OSError: pass
        for _ in range(40):
            if not os.path.exists(raw): print("GOTOWE: bootloader przyjął plik i uruchamia nowy firmware."); return
            time.sleep(0.5)
        print("UWAGA: dysk nadal widoczny. Spójrz na ekran oscyloskopu i sprawdź, czy wystartował.")
    finally:
        time.sleep(4)                                # system mógłby zamontować dysk tuż po zamknięciu
        guard.terminate()

if __name__ == "__main__": main()
