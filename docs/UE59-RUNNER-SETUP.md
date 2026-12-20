# Unreal Engine 5.9 — Self-Hosted CI Runner & macOS Setup Guide

This guide covers provisioning the dedicated **Ubuntu 24.04 `ue59` GitHub Actions runner VM**
(Tier 2 CI) and setting up **Unreal Engine 5.9 + Unreal MCP** on Brent's M-series Mac.

---

## 1. Self-Hosted Linux Runner VM (`[self-hosted, linux, ue59]`)

### Recommended VM Specs
- **OS:** Ubuntu 24.04 LTS (x86_64)
- **CPU:** 8+ vCPUs (12–16 vCPUs ideal for fast C++ compiles)
- **RAM:** 32 GB (minimum 24 GB for `UnrealBuildTool` + linking)
- **Disk:** 150–200 GB SSD (UE 5.9 Linux install + Derived Data Cache + workspace)

### Step A — Install Base Toolchain & Unreal Engine 5.9 (Linux)
```bash
sudo apt-get update && sudo apt-get install -y \
  build-essential clang lld cmake git curl jq unzip python3
```
1. Download the **Unreal Engine 5.9 Linux** binary archive from Epic's Developer Portal / Linux
   download page (or build from the UE 5.9 GitHub repo) and extract it to `/opt/unreal/UE_5.9`.
2. Export `UE_ROOT=/opt/unreal/UE_5.9` in `/etc/environment` (or the runner's `.env` file) so CI
   workflows find `Engine/Build/BatchFiles/RunUAT.sh` and `Engine/Binaries/Linux/UnrealEditor-Cmd`
   automatically.
3. Verify headless invocation:
   ```bash
   /opt/unreal/UE_5.9/Engine/Binaries/Linux/UnrealEditor-Cmd -version
   ```

### Step B — Register the GitHub Actions Runner
1. Open **GitHub → `bbengt1/aethervale` → Settings → Actions → Runners → New self-hosted runner**
   (select **Linux / x64**).
2. Follow GitHub's download & `./config.sh` commands, adding the custom label **`ue59`**:
   ```bash
   ./config.sh --url https://github.com/bbengt1/aethervale \
     --token <REGISTRATION_TOKEN> \
     --name aethervale-ue59-runner \
     --labels self-hosted,linux,ue59
   ```
3. Install and start as a systemd service:
   ```bash
   sudo ./svc.sh install && sudo ./svc.sh start
   ```

### Step C — Public-Repo Security Settings (Required)
Because `bbengt1/aethervale` is a **public** repository:
1. In **Settings → Actions → General → Fork pull request workflows from outside collaborators**,
   keep **"Require approval for all outside collaborators"** enabled.
2. Our `.github/workflows/ue59-self-hosted.yml` also enforces:
   ```yaml
   if: github.event_name == 'push' || github.event.pull_request.head.repo.full_name == github.repository
   ```
   so untrusted fork PRs can never execute on your LAN VM.

---

## 2. M-Series macOS Setup (Local Play & Unreal MCP)

1. Install **Xcode** (latest stable from App Store) and accept the license (`sudo xcodebuild -license accept`).
2. Install **Epic Games Launcher** and install **Unreal Engine 5.9** (Apple Silicon).
3. Pull `main` and open `client-ue/Aethervale.uproject` in UE 5.9 (it will compile `AethervaleCore`
   and `AethervaleClient` on first open).
4. *(Optional — AI Agent Workflow)* In UE 5.9 **Edit → Plugins**, enable **Unreal MCP** and
   **Python Editor Script Plugin**, and in **Editor Preferences**, enable **Unreal Assistant
   (Agent Client Protocol)** so local AI agents can inspect the viewport, run Python level scripts,
   and pull Fab / MetaHuman 5.9 assets directly into the project.
