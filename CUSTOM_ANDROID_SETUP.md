# Setup locale e build per Brave Android (`custom-android`)

Questo branch è configurato per sviluppare modifiche a Brave Browser per Android qui su Windows (senza scaricare decine di GB di sorgenti Chromium sul portatile) e compilare poi l'`.apk` su un ambiente Linux/CI dedicato.

## 1. Stato attuale del workspace
- **Repository**: `brave/src/brave` (`custom-android` basato su `brave/brave-core`).
- **Configurazione Android locale**: `.env` (gitignored, modello in `android.env.example`) con `target_os=android`, `target_arch=arm64`, `lean_sync=true`, `default_build_config=Release`.
- **Toolchain JS separata**: Node `v26.14.0` + `pnpm 11.29.0` installati sotto `nvm` (senza toccare il Node `24.10.0` usato dal progetto Electron desktop nella root).

Per aprire una shell PowerShell pronta in `brave/src/brave`:
```powershell
.\script\win-brave-env.ps1
```

## 2. Dove modificare Brave Android
- **UI e logica Java/Kotlin Android**: `android/java/org/chromium/chrome/browser/` (es. `brave_leo/`, `brave_news/`, `crypto_wallet/`, `cosmetic_filters/`, `settings/`, `shields/`, `toolbar/`).
- **Risorse e layout Android**: `android/java/res/` e `android/brave_java_resources.gni` / `android/brave_java_sources.gni`.
- **Override su file upstream Chromium**: `chromium_src/` (C++ e Java) e `patches/` (patch `.patch`).
- **Componenti C++/Rust condivisi (Shields, Adblock, Privacy)**: `components/` e `browser/`.

## 3. Verifiche locali leggere (funzionano subito su Windows)
Dalla shell attivata con `.\script\win-brave-env.ps1`:
- `pnpm run versions` — verifica i target `chrome` e `brave-core` letti da `.env`/`package.json`.
- `pnpm run help` — mostra i comandi disponibili della CLI di `brave-core`.
- `pnpm exec eslint --quiet <percorso_file>` — controllo lint mirato su un singolo file JS/TS modificato (`pnpm run eslint` controlla l'intero repo).
- `pnpm run format` — formattazione automatica sui file modificati.

> Nota: comandi che richiedono il checkout `src/` di Chromium (`init`, `sync`, `gn_check`, `build`) o tipi completi del monorepo girano su Linux/CI dopo `init`.

## 4. Come compilare l'APK finale (Linux / CI / VM)
Chromium Android non può essere compilato su Windows nativo: richiede Linux x86-64, almeno **100 GB liberi su disco** e idealmente **> 16 GB di RAM**.

- **Opzione A — VM Linux / Server / WSL2 dedicata**:
  Clona il tuo fork in `~/brave/src/brave` su ext4 Linux ed esegui:
  ```bash
  bash ./script/build-android-linux.sh
  ```
  (Variabili opzionali: `TARGET_ARCH=arm64|arm|x64|x86`, `BUILD_CONFIG=Release|Debug|Static`, `EXTRA_GN="symbol_level:0"`).
- **Opzione B — GitHub Actions**:
  Fai push del branch `custom-android` sul tuo repository GitHub e avvia manualmente il workflow `.github/workflows/custom-android-build.yml` (`workflow_dispatch`) scegliendo un runner Linux `self-hosted` o un runner GitHub con spazio sufficiente (>= 120 GB liberi). L'`.apk` viene pubblicato come artifact del job.
