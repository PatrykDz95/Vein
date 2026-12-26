Vein board test
===============

Tries vein-runner on a real ESP32 (C3, C6 and S3 too) or Raspberry Pi Pico and writes down how it went.

1. Install Python 3, then:  pip install esptool
2. Plug the board into USB, with nothing else connected to its pins. Hold a Pico's BOOTSEL button while
   you do.
3. In this folder:  python3 board_test.py     (Windows: py board_test.py)

It puts vein-runner on the board, over whatever is there now, and takes about four minutes. At the
end it asks for your Wi-Fi (2.4 GHz), which you can skip. The password stays on the board and is not in
the report; nothing is sent anywhere.

Then send board-report.txt, or open an issue with it: https://github.com/PatrykDz95/Vein/issues

If the board is not found: another cable (many carry only power), or on Linux
"sudo usermod -aG dialout $USER" and logging in again. If flashing does not start: hold the BOOT button
while the script starts.
