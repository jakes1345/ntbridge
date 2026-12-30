# Installing NTBridge

Pick whichever install method matches your setup:

## Option 1: Rebase an Existing Fedora Atomic / Kinoite / Bazzite PC (Fastest)

If you already run Fedora Kinoite, Silverblue, or any Universal Blue image:

```bash
sudo bootc switch ghcr.io/jakes1345/ntbridge-os:latest
sudo systemctl reboot
```

On reboot:
1. Sign in with your **normal Linux username & password** at the SDDM login screen (choose **Plasma (Wayland)** or **NTBridge Gaming Mode**).
2. The **NTBridge First-Boot Setup Wizard** opens automatically on first login to configure gaming stores, pair your Windows partition, and export `NTBridge-Windows-Kit`.

*(Make sure the GHCR package visibility is set to Public in GitHub Package Settings if pulling anonymously.)*

## Option 2: Fresh Bootable Installer ISO (Normal Anaconda Setup)

1. Trigger the **Release NTBridge** workflow in GitHub Actions with `build_iso: true` (or run `./os/scripts/build-iso.sh` locally on Linux with Podman).
2. Flash `ntbridge-os.iso` to a USB stick (Ventoy, Fedora Media Writer, or `dd`).
3. Boot the USB and walk through the normal graphical **Anaconda installer** (create your username, password, timezone, and leave space for / preserve your Windows gaming partition).
4. Reboot → normal **SDDM password login** → **NTBridge First-Boot Setup Wizard**.

## Option 3: Install on Any Existing Linux Distro (Ubuntu, Arch, Fedora, Debian)

```bash
git clone https://github.com/jakes1345/ntbridge.git
cd ntbridge
make
sudo make install
ntbridge-oobe   # Launch First-Boot Setup Wizard
ntswitch gui    # Launch Desktop Game Launcher (keyboard, mouse, and gamepad)
```

## Pairing Your Windows Partition (Apex, VALORANT, Native Game Pass)

1. Export the Windows Setup Kit from the Setup Wizard or run:
   ```bash
   ntswitch export-kit ~/NTBridge-Windows-Kit
   ```
   (Or download `NTBridge-Windows-Kit.zip` from GitHub Releases.)
2. Boot into Windows normally, sign in, open **Administrator PowerShell** in that folder, and run:
   ```powershell
   .\install-runner.ps1      # Keeps normal Windows login; registers SYSTEM ESP bridge
   .\debloat-console.ps1     # Optional safe debloat (preserves Game Pass, Store, TPM, anti-cheat)
   .\scan-games.ps1          # Exports Steam, Game Pass, Riot, and Epic games to ESP
   ```
3. Reboot back into Linux and run `ntswitch sync`.
