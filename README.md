<p align="center">
  <img src="docs/helixgram-icon.png" alt="HelixGram Desktop" width="128" height="128" />
</p>

<h1 align="center">HelixGram Desktop</h1>

<p align="center">
  Custom cross-platform Telegram Desktop client (Windows x64, Linux x64, macOS arm64) built on official Telegram Desktop <code>7.5.3</code> with the <strong>HelixGram+</strong> suite and continuous upstream sync.
</p>

<p align="center">
  <a href="https://github.com/Dushnilin/HelixGram-Desktop/releases"><strong>Download Latest Release</strong></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/Dushnilin/HelixGram"><strong>HelixGram Android</strong></a>
</p>

## Features

- **Isolated desktop identity** — custom HelixGram icons, separate data folder (`HelixGram Desktop` / `HelixGramDesktop`), and independent app IDs so it runs cleanly alongside official Telegram Desktop.
- **Built-in GitHub Releases Auto-Updater** — checks `Dushnilin/HelixGram-Desktop` releases directly, verifies SHA-256 checksums, and downloads/launches updates without relying on third-party servers.
- **HelixGram+ Suite** (isolated in `Telegram/SourceFiles/helix/`):
  - **Ghost Mode & Local History** — stay invisible (block read receipts, typing/online status, story views) and keep a local database of deleted & edited messages with a global feed across all chats.
  - **Content Freedom** — bypass `noforwards` copy/save restrictions, Smart Re-upload Forward from restricted chats, save one-time TTL media, and full sponsored/ad blocking.
  - **HelixArchive (ZIP Chat Export)** — export any chat (including restricted chats) into `.zip` with offline interactive HTML, JSON, LLM-ready Markdown, merged deleted/edited history, and optional WinZip AES-256 encryption.
  - **AI Tools** — chat summary with clickable jump links, AI Compose rewrite/translate assistant, and voice/video transcription takeaways via OpenAI-compatible, Gemini, or local Ollama endpoints.
  - **Privacy & Power QoL** — Hidden Chats Vault (PIN-unlocked via search), EXIF/GPS metadata stripping when sending images as files, automatic URL tracker cleaning (`utm_*`, `fbclid`, `yclid`, etc.), local contact/chat notes (sync-compatible with HelixGram Android), and local profile change history.

## Releases & CI

- **Build & Cache (`.github/workflows/build.yml`)** — caches Release-only native libraries (`Qt6`, `FFmpeg`, `tg_owt`, `OpenSSL`, Rust crates) separately for Windows x64, Linux x64 (Docker `centos_env` + `ccache`), and macOS arm64.
- **Release (`.github/workflows/release.yml`)** — builds and publishes `win64-portable.zip`, `linux-x64.tar.xz`, `macos-arm64.zip`, and `SHA256SUMS.txt` on every `v*` tag.

## License

HelixGram Desktop is licensed under the GNU General Public License v3.0 (with OpenSSL exception). See [LICENSE](LICENSE) for details.
