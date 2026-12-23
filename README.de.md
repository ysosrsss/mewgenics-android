> Diese Übersetzung beschreibt die ursprüngliche Version 0.3.7. Aktuell ist die [englische README](README.md).

# Mewgenics – Android-Port (Clean-Room Lazy JIT & Statische Rekompilierung)

Die PC-Version von **Mewgenics** als native Android-App (arm64) auf einer eigenen kleinen
Win64-Laufzeit mit SDL3 und OpenGL ES – kein Emulator, kein Wine, kein Box64.

Zwei Modi werden unterstützt:
- **Clean-Room Lazy JIT (`--lazy`, Standard / empfohlen):** Ein On-Device-JIT aus Rust + `iced-x86`
  + **Cranelift ARM64** übersetzt x86-64-Funktionen direkt auf dem Gerät aus **deiner eigenen**
  Steam-`Mewgenics.exe` in nativen ARM64-Maschinencode und speichert ihn dauerhaft im Geräte-Cache
  (`user/jit_cache/`). Die APK enthält **null Spielcode und null Spieldaten** (~12 MB `libmain.so`),
  funktioniert auch mit neueren Steam-Updates und läuft mit **100–120 fps** bei ~200 ms Warmstart.
- **Experten-AOT (Statische Rekompilierung):** Übersetzt `Mewgenics.exe` vorab mit `pcrecomp` nach
  C und kompiliert lokal mit dem Android-NDK (für Build `1.1.21239`).

**Hier werden keinerlei Spieldateien verteilt.** Du stellst `Mewgenics.exe` und `resources.gpak` aus
**deiner eigenen** Steam-Kopie auf dem Gerät bereit. Mewgenics ist © Glaiel Games / Edmund
McMillen und Tyler Glaiel; dieses Projekt steht in keiner Verbindung zu ihnen.

*English version: [README.md](README.md)*

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/images/battle-fold8.jpg" alt="Kampf mit Bewegungsvorschau auf dem Galaxy Z Fold8, 120 fps"><br><sub>Kampf mit Bewegungsvorschau auf dem Galaxy Z Fold8, 120 fps</sub></td>
    <td width="50%"><img src="docs/images/battle-alley.jpg" alt="Kampf in der Gasse"><br><sub>Kampf in „The Alley“ (Galaxy Tab S8 Ultra)</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/house.jpg" alt="Das Haus: Zucht, Tag beenden, Abenteuerkiste"><br><sub>Das Haus: Zucht, Tag beenden, die Abenteuerkiste</sub></td>
    <td width="50%"><img src="docs/images/map-alley.jpg" alt="Abenteuerkarte"><br><sub>Abenteuerkarte</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/collars.jpg" alt="Klassen-Halsbänder per Fingerziehen ausrüsten"><br><sub>Klassen-Halsbänder, per Fingerziehen ausgerüstet</sub></td>
    <td width="50%"><img src="docs/images/main-menu.jpg" alt="Hauptmenü"><br><sub>Hauptmenü</sub></td>
  </tr>
</table>

## Stand

Spielbar. Auf Geräten geprüft: Start, Menüs, Spielstände, Kampf-Tutorial, Karten-Ereignisse,
Inventar, Bosskampf, das Haus (Zucht, Tag beenden / Nacht / nächster Tag, Kätzchen), Abenteuer mit
Klassen-Halsbändern und Ausrüstung, Pausieren/Fortsetzen, „Speichern und Beenden“. Details und
Belege: [`port/RECOMP_STATUS.md`](port/RECOMP_STATUS.md).

| Gerät | GPU | Ergebnis |
|---|---|---|
| Galaxy Tab S8 Ultra (Android 16) | Adreno 730 | 60–120 fps |
| Galaxy Z Fold8 (Android 17) | Adreno 840 | 120 fps |

Voraussetzungen: arm64, Android 10+, OpenGL ES 3.1, etwa 8 GB RAM oder mehr (das Spiel braucht
mit dem eingebauten Sparprofil rund 3,5 GB), etwa 6 GB freier Speicher für die Spieldaten.

## Bauen

### Option A: Clean-Room Lazy JIT APK (empfohlen, ~3 Minuten, keine EXE beim Bauen nötig)

Alternativ direkt die fertige Clean-Room-APK aus den [GitHub Releases](../../releases) laden – sie
enthält null Spielcode und nutzt deine Steam-`Mewgenics.exe` direkt auf dem Gerät.

```sh
git clone <dieses Repository> mewgenics-android && cd mewgenics-android
docker build -t mewgenics-build docker/                     # Rust + NDK + Android SDK
docker run --rm -v "$PWD":/w mewgenics-build tools/build.sh --lazy
```

Baut `jit/` (`libmewjit.a`), linkt `libmain.so` (~12 MB, null gelifteter Code) und schreibt
`out/Mewgenics-Android-Lazy-<Version>.apk`.

### Option B: Experten-AOT-Rekompilierung (benötigt Steam-Build `1.1.21239`)

Du brauchst genau den Steam-Build für den AOT-Lift: `Mewgenics.exe` **1.1.21239**, SHA-256
`4127cd6a792ae528bca6f65a8873dd61789591937d87656c2b586a5e30eb77ea`, Docker und rund 20 GB Platz.

```sh
docker run --rm -v "$PWD":/w -v "/pfad/zu/steamapps/common/Mewgenics":/game:ro \
  mewgenics-build tools/build.sh /game/Mewgenics.exe
```

`tools/build.sh` holt die fest versionierten Fremdquellen (`tools/fetch_deps.sh`), katalogisiert und
übersetzt die EXE nach C (`gen/`, rund 56.000 Funktionen), kompiliert alles für arm64 (beim ersten
Mal 30–60 Minuten) und schreibt `out/Mewgenics-Android-<Version>.apk`. Mit eigenem Schlüssel
signieren: `MEW_KEYSTORE`, `MEW_KEYSTORE_PASSWORD`, `MEW_KEY_ALIAS`, `MEW_KEY_PASSWORD` setzen
(mit `-e` an `docker run` übergeben).

## Installieren und spielen

1. `adb install -r out/Mewgenics-Android-<Version>.apk`
2. `Mewgenics.exe` und `resources.gpak` (5,1 GB) aus deinem Steam-Ordner aufs Gerät bringen –
   entweder im Launcher über „Spieldaten importieren“ (Mewgenics-Ordner wählen) oder beide Dateien
   nach `Android/data/io.github.ysosrsss.mewgenics/files/game/` oder `Android/obb/io.github.ysosrsss.mewgenics/` kopieren.
3. „Mewgenics“ starten, „Spielen“ tippen. Der erste Start baut die Textur-Atlanten (rund 30 s).

Bedienung: Tippen = Klicken (auf einem Kampffeld zeigt das erste Tippen den Weg, das zweite
bestätigt – wie Maus-Hover und Klick im Original), mit einem Finger ziehen = Ziehen (Katzen ins Haus,
Gegenstände), Zwei-Finger-Tipp = Rechtsklick, Drei-Finger-Tipp = Mittelklick (Taktikansicht),
Android-Zurück = Escape (Pausenmenü). Eine kompakte, verschiebbare & einklappbare **R / M**-Leiste
(im Launcher standardmäßig aktiv) macht Rechtsklick (`R` tippen = einmalig, `R` gedrückt halten =
dauerhaft) und Mittelklick / Taktikansicht (`M` tippen) bequem mit einem Daumen nutzbar.

Im Launcher stehen drei Render-Auflösungen zur Wahl: **Leistung (max. 1280 px Breite)** für
flüssigen Regen & große Kämpfe auf Mittelklasse-/Mali-GPUs, **Standard (1920 px)** und **Volle
Bildschirmauflösung** (schärfer, langsamer). Auf Android wird in `settings.txt` ein Sparprofil
erzwungen (`texture_scale_big 0.5`, `curve_resolution 2.5`, kleinerer Sound-Cache, kein MSAA), weil
manche Hersteller Vordergrund-Apps über rund 4 GB anonymem Speicher beenden. Spielstände liegen in
`Android/data/io.github.ysosrsss.mewgenics/files/user/` und lassen sich direkt im Launcher vom PC importieren
(`steamcampaign01..03.sav`) oder wieder exportieren.

## Wie es funktioniert

- **Ausführung (Lazy JIT oder AOT):**
  - *Lazy JIT (`jit/`, `runtime/src/w64_jit.c`):* Clean-Room-Rust-Crate mit `iced-x86` und
    `cranelift-codegen` kompiliert x86-64-Funktionen direkt aus dem gemappten PE-Abbild bei Bedarf
    in nativen ARM64-Maschinencode (mit 1.024-Instruktionen-Chunking für riesige Funktionen,
    Win64-`.pdata`-C++-EH-Unterstützung und ASLR-sicherem On-Device-Cache in `user/jit_cache/`).
  - *Experten-AOT-Lift:* `generate64` von [pcrecomp](https://github.com/sp00nznet/pcrecomp) (fest
    versioniert, plus [`tools/patches/pcrecomp-mewgenics.patch`](tools/patches/pcrecomp-mewgenics.patch))
    übersetzt jede Funktion nach C; `tools/directcalls.py` und `tools/shadowcpu.py` machen daraus
    direkte Aufrufe und halten die Register für die Geschwindigkeit in lokalen Variablen.
- **Laufzeit** (`runtime/src`): PE-Lader an der bevorzugten Basisadresse, TEB/PEB/TLS, der Teil von
  kernel32, den CRT und Spiel nutzen, Win32-GUI-Stubs, Steam-API-Stubs (auf Android gibt es kein
  Steam), Win64-Varargs-printf, Host-Ersatz für die heißesten Bibliotheksroutinen (miniz, stb_dxt).
- **SDL**: Das Spiel bindet SDL 3.2.12 statisch *mit dynapi* ein; die Laufzeit beantwortet
  `SDL_DYNAPI_entry` und füllt die Sprungtabelle mit Thunks auf das echte SDL3 unter Android.
- **OpenGL → GLES**: 3.293 generierte GL-Thunks (Khronos `gl.xml`); GLSL-150-Shader werden zur
  Laufzeit mit glslang + SPIRV-Cross nach ESSL 3.10 übersetzt; DXT-Texturen werden nach RGBA8
  dekodiert; Unterschiede bei Blit, Caps und Formaten behandelt `gl_es.c`.
- **Android-App** (`android/`): Launcher (Datenimport, Optionen) und eine SDL-Activity; die
  Touch→Maus-Zuordnung mit Rechtsklick und Ziehen steckt in `runtime/src/sdl_bridge.c`.

## Entwicklung

Ein Linux-Debug-Host (Xvfb + Mesa, Desktop-GL oder GLES) führt dieselbe Laufzeit und denselben
übersetzten Code aus: `tools/build_host_deps.sh`, `tools/build_stale.sh`, `tools/hostlink.sh`,
dann `GAME_DIR=/pfad/zu/Mewgenics tools/hostrun.sh <name> <sekunden>`. Debug-Schalter (`W64_*`-
Umgebungsvariablen: Tracing, GL-Fehlerprüfung, Profiler, Skript-Eingaben, Frame-Capture) und der
Ablauf auf Geräten stehen in [`AGENTS.md`](AGENTS.md).

## Lizenz

Der Code in diesem Repository steht unter MIT (siehe [`LICENSE`](LICENSE)). Fremdkomponenten und
ihre Lizenzen: [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). Das Spiel, sein Code und seine
Daten sind davon nicht erfasst und gehören ihren Eigentümern.
