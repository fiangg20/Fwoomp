# Fwoomp

Send files between your phone and your Windows PC over the same WiFi. No cable, no internet, nothing to install on the phone.

## How it works

1. Open Fwoomp on the PC. It shows a QR code.
2. Scan the QR code with the phone camera and open the link.
3. On the phone page, tap "Tap to choose files" to send files to the PC. They are saved in the folder shown in the Activity list (default: Downloads\Fwoomp).
4. To send from the PC to the phone, drag files into the Fwoomp window (or click "Add files..."). They appear on the phone page, tap one to download it.

Notes:

- The phone and the PC must be on the same WiFi (or the PC can share a Mobile hotspot that the phone joins).
- If you installed with the setup wizard and ticked the firewall option, nothing more is needed. If you run the portable exe, Windows Firewall asks for permission the first time: click "Allow access" and keep "Private networks" ticked.
- If the PC has several networks (for example VPN or Ethernet and WiFi), click "Switch network" until the address matches your WiFi.
- The link contains a random key that changes every time the app starts, so other people on the same network cannot open it without the QR code.

## Build it on GitHub (no Visual Studio needed)

1. Unzip the file. Open the unzipped folder until you see `CMakeLists.txt`, `main.cpp` and `app.ico`. (If you see another folder with the same name inside, go into it.)
2. Go to github.com/new, type a name, click **Create repository**.
3. Click the **uploading an existing file** link. Select everything INSIDE the folder (not the folder itself), drag it into the page, wait until it finishes, then click **Commit changes**.
4. Click the **Actions** tab. Wait 2 to 5 minutes for a green check. (If nothing starts, click the workflow name, then **Run workflow**.)
5. When the check is green, open the repo's **Releases** page (right side of the repo page) and download `Fwoomp-Setup.exe`. Double-click it. If Windows shows "Windows protected your PC", click **More info**, then **Run anyway**.
6. Follow the setup wizard: choose the folder, tick "Create a desktop shortcut" and "Allow Fwoomp through Windows Firewall", click **Install**, then **Finish**. Fwoomp is also in the Start menu, and it can be removed from Windows Settings > Apps.

`Fwoomp.exe` in the same Releases page is the portable version that runs without installing. It makes Windows Firewall ask for permission the first time.
