# Setup locale, Brave Recall e aggiornamenti (`brave`)

Questo branch (`brave`, basato su `brave/brave-core`) integra **Brave Recall** internamente in Brave Browser per Android ed è configurato per svilupparlo su Windows e compilare l'`.apk` su Linux/CI.

## 1. Repository e branch su GitHub (`SaviDev`)
- **Fork GitHub**: `SaviDev/brave-core` (`origin`), collegato a `brave/brave-core` (`upstream`).
- **Branch principale personalizzato**: `brave`.
- **Toolchain JS locale (Windows)**: Node `v26.14.0` + `pnpm 11.29.0` via `.\script\win-brave-env.ps1`.

## 2. Come è integrato Brave Recall (isolato per aggiornamenti facili)
Quasi tutto il codice di Recall vive in cartelle dedicate separate dal resto di Brave:
- `components/brave_recall/` — logica condivisa URL/filtri privacy (no incognito, motori di ricerca, reti locali, siti esclusi, estrazione Google AI Overview / AI Mode), database SQLite locale (`Recall.db`), download opzionale del modello `EmbeddingGemma 300M` (`~329 MB` da Hugging Face).
- `browser/brave_recall/` — `RecallServiceFactory` (esclude profili Off-The-Record/Incognito) e `RecallTabHelper` (cattura `document.body.innerText` visibile nelle schede non incognito senza `AccessibilityService`).
- `browser/ui/webui/brave_recall/` & `components/brave_recall_ui/` — pagina interna `brave://recall/` con WebWorker `onnxruntime-web` WASM + tokenizer Gemma puro TypeScript + quantizzazione vettori `260` byte + ricerca testuale/semantica e impostazioni.
- **Punti di aggancio minimi su Brave upstream** (facili da fare `merge`):
  - Voce **"Recall"** nel menu principale Android (`BraveTabbedAppMenuPropertiesDelegate.java`, `BraveActivity.java`, `CustomizeBraveMenu.java`, `brave_ids.xml`, `android_brave_strings.grd`);
  - Registrazione servizio, preferenze, TabHelper WebUI e risorse in `brave_profile_prefs.cc`, `browser_context_keyed_service_factories.cc`, `brave_tab_features.*`, `chrome_web_ui_configs.cc`.

## 3. Come aggiornare quando esce un nuovo Brave ufficiale
- **Sync automatico GitHub Actions**: `.github/workflows/sync-upstream-brave.yml` controlla ogni lunedì `brave/brave-core` (o puoi lanciarlo a mano scegliendo un tag come `v1.104.x`) e apre una PR automatica sul branch `brave` se il merge è pulito.
- **Sync manuale da terminale**:
  ```powershell
  git fetch upstream master
  git merge FETCH_HEAD
  ```
- **Aggiornamento sul telefono Android**: compila l'APK su Linux/CI con `.github/workflows/custom-android-build.yml` (o `bash ./script/build-android-linux.sh`) usando **sempre la stessa chiave di firma Android (keystore)**, così puoi installare il nuovo `.apk` sopra il precedente conservando segnalibri, preferenze, cronologia e database Recall.
