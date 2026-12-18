# Testplan Horizon Client (seit 0.1.0, Stand 0.3.0 vom 12.11.2026)

Nur die Testkopien, nie die echten Ordner. Die Testkopien liegen bei mir unter `%USERPROFILE%\Games\`. Bei jedem Test entsteht `horizon\logs\<Datum_Uhrzeit>.log` im Spielordner. Wenn etwas nicht geht: genau diese Datei schicken.

**Tasten:** Menü **Einfg (Insert)**. Die Num-0-Taste (Einfg bei ausgeschaltetem NumLock) zählt absichtlich nicht, weil TM das Ziffernfeld für Kameras nutzt. Die Taste lässt sich im Menü unter Horizon › General ändern: auf Change klicken und die neue Taste drücken, oder eine der Vorschläge wählen (F2, #, +, Strg+Tab). Esc schließt das Menü, ohne dass das Spiel das Esc bekommt. Maus an den oberen Bildschirmrand: die schmale Horizon-Leiste.

**Start ohne Mods:** beim Spielstart Shift halten (Host läuft, keine Plugins). Strg+Shift: Horizon wird gar nicht geladen.

## 1. ESWC so wie installiert (mit altem Autosave in der Kette)

Ordner `%USERPROFILE%\Games\TMN-ESWC-horizon-test`, Start `TmNationsESWC.exe`.
Was dort liegt: `dinput8.dll` = Horizon Legacy Loader, `dinput8.chain.dll` = dein alter Autosave-Loader 1.2 (vorher dinput8.dll), `d3d9.dll` = TMVS wie in deinem Ordner, `horizon\` = Host + Autosave-Plugin.

1. Spiel starten, Login wie immer. Im Hauptmenü Einfg drücken: großes Menü mit Seitenleiste (MODS, HORIZON, OTHER MODS).
2. ESWC Autosave steht auf **Off** mit dem Hinweis, dass der alte Loader aktiv ist (sonst würde doppelt gespeichert). Unter OTHER MODS: „ESWC Autosave (old loader)“ und „TM Vibrant Shaders“.
3. Menü zu, F8: TMVS-Menü geht wie gewohnt. Beide Menüs zusammen offen: sag mir, ob sich etwas überlagert oder flackert.
4. Ein Solo-Rennen fahren: Das alte Autosave speichert wie immer (eswc_autosave.log).
5. Maus an den oberen Rand: Leiste fährt ein, Klick auf „Menu“ öffnet das Menü.

Im Log suchen:
- `chain: dinput8.chain.dll ... it is the ESWC Autosave loader`
- `d3d: device ... hooked: Present and Reset`, `overlay: ready ... menu key Insert`
- `hook: CTrackManiaRace::OnFinishLine ... chained onto another mod's jump` (Horizon hängt sich hinter den alten Autosave)
- `event: map loaded`, `event: race start`, `event: checkpoint N at ... ms`, `event: finish ... ms`, `event: race end (solo end screen ...)`
- `online: fix NOT active` ist hier normal: das macht der alte Autosave schon.

## 2. ESWC mit dem Autosave-Plugin statt des alten Loaders

1. Im Menü ESWC Autosave auf **On** schalten (Hinweis „applies after a restart“ ist richtig), Spiel beenden.
2. Im Ordner `dinput8.chain.dll` umbenennen in `dinput8.chain.dll.off`.
3. Spiel starten. ESWC Autosave steht auf On; seine Seite zeigt Mode (best/all), die Häkchen und „Save now“ (F9).
4. Solo fahren bis ins Ziel (neue Bestzeit): Replay liegt in „My Replays“; auf der Seite steht „Saved: …“.
5. Online/LAN: nach dem Rennen speichert es das vorige Replay (wie früher), plus TMX-Kopie bei mehreren Geistern.

Im Log: `[eswc-autosave] started`, `hook: ... OnFinishLine ... installed`, `[eswc-autosave] [Solo] SAVED (finish): ...`, `online: fix active` (Login muss weiter klappen).

## 2b. ESWC Entwicklerstand (Horizon 0.2.0 + TMVS mit Handshake + Node Explorer)

Ordner: `%USERPROFILE%\Games\TMN-ESWC-horizon-next` (Kopie von TMN-ESWC-horizon-test). Darin: Horizon Host 0.2.0 vom Branch `next` (gleicher Build wie in TMSunrise-horizon-next), das alte Autosave weiter als `dinput8.chain.dll`, TM Vibrant Shaders vom Branch horizon-coop (8e2a099 + a3dcd02) als `d3d9.dll` (das bisherige liegt als `d3d9.dll.tmvs-1.5-test` daneben), Node Explorer 0.1.0, TMX Upload (aus). Die getesteten Ordner bleiben auf 0.1.0. ESWC meldet sich beim Start online an wie sonst auch.

1. Spiel starten. Horizon-Log (`horizon\logs\`, neueste Datei): `[node-explorer] started: Node Explorer 0.1.0 ...`, unter Other mods steht TM Vibrant Shaders. TMVS-Log (`tmvs.log`, Ordner über das TMVS-Menü): `horizon: Horizon Host 0.2.0 found (host.dll): our menu gives way to its menu, ...`.
2. TMVS-Menü (F8) öffnen, dann Insert: das TMVS-Menü verschwindet, solange das Horizon-Menü offen ist (tmvs.log: `menu: hidden while the Horizon menu is open`), und kommt nach dem Schließen zurück. F7 (Effekte an/aus) geht weiter, auch bei offenem Horizon-Menü.
3. Ein Rennen fahren und mit F3 einen Clip speichern, während die Horizon-Leiste oben zu sehen ist (Maus an den oberen Rand): im Clip ist keine Horizon-Leiste und kein Horizon-Fenster. F12-Foto: ebenso.
4. Insert → Node Explorer → App: die Werte des Spiels erscheinen (z. B. die laufende Strecke), ändern sich beim Kartenwechsel, nichts lässt sich schreiben.
5. Aussehen: Knöpfe sind heller als die Karten, General/Hotkeys/Log/About haben Symbole, Node Explorer und TMX Upload stehen unter Mods (TMX Upload aus).
6. Altes Autosave: speichert nach dem Ziel wie bisher (`eswc_autosave.log`). Das Autosave-Plugin bleibt aus, solange `dinput8.chain.dll` da ist.
7. Bei Problemen: neueste Horizon-Log-Datei und `tmvs.log` schicken. Zurück: wieder TMN-ESWC-horizon-test benutzen.

## 3. Sunrise

Ordner `%USERPROFILE%\Games\TMSunrise-horizon-test`, Start `TmSunrise.exe` (hat seinen eigenen d3d9.dll-Wrapper, Horizon arbeitet damit).
Kurz von mir automatisch getestet (ohne Online-Login, Prozess danach beendet): Gerät gehookt, Overlay bereit, Reset auf 2560x1440 ok, Spielzustand „Main menu“ erkannt. Bitte prüfen:
1. Einfg: Menü erscheint (keine Plugins installiert, also leere MODS-Liste mit Hinweis), Leiste am oberen Rand.
2. Ein Rennen starten: Log zeigt `event: map loaded "<Name>"` und `event: game state Solo race`. Ziel/Checkpoints gibt es auf Sunrise noch nicht (steht so im Log).

## 3b. Sunrise mit Ziel-Ereignissen (Entwicklerstand)

Ordner: `%USERPROFILE%\Games\TMSunrise-horizon-next` (Kopie von TMSunrise-horizon-test). Darin: Horizon Host 0.2.0 vom Branch `next` (Commit 46759cc), Legacy Randomizer 0.2.0 aus legacy-randomizer 3348e97 (nutzt echte Rennereignisse, wenn der Host sie liefert), TMX Upload (aus). Die getesteten Ordner bleiben auf 0.1.0.

Neu in Sunrise: Start, Checkpoint, Ziel und Ende des Solo-Rennens kommen aus dem Spiel selbst (statische Adressen, beim Start nur gesetzt, wenn die Bytes genau passen). Respawn und das Ende eines Netzwerk-Rennens gibt es auf Sunrise noch nicht.

1. `TmSunrise.exe` im Ordner starten. Im Log (`horizon\logs\`, neueste Datei) steht: `Sunrise events (...): start on, finish on, checkpoint on, solo race end on`.
2. Eine Solo-Strecke fahren. Im Log je Lauf: `event: race start`, bei jedem Checkpoint `event: checkpoint` (Zeit prüfen: passt sie zur Anzeige im Spiel? Sie ist noch nicht im Spiel bestätigt), im Ziel `event: finish` mit der Zeit, danach `race end`. Insert drücken: der Status zeigt auf dem Endbildschirm "End of race".
3. Neustart mit Entf / Respawn: Start kommt neu, Respawn wird (noch) nicht gemeldet.
4. Legacy Randomizer im Menü öffnen und eine Runde starten: er sollte die Zielankunft jetzt selbst erkennen, ohne dass du etwas drücken musst.
5. Menü (Insert): General, Hotkeys, Log und About haben jetzt Symbole, Knöpfe sind heller als die Karten. TMX Upload steht unter Mods und ist aus.
6. Wenn etwas hängt oder abstürzt: die neueste Log-Datei schicken. Zurück auf den getesteten Stand: einfach wieder TMSunrise-horizon-test benutzen.

Automatischer Kurztest (ohne Anmeldung, 30 s, nur Hauptmenü): alle vier Stellen gesetzt, Randomizer geladen, kein Fehler.

## 4. Forever über TMLoader (experimentell, nur wenn Zeit ist)

Nicht installiert (dein TMLoader-Ordner bleibt unberührt). Zum Testen: `dist\tmloader\Horizon Host` (im Repo nach `build.cmd package`) nach `%LOCALAPPDATA%\TMLoader\database\TmForever\products\` kopieren, im TMLoader „Horizon Host“ anhaken, starten. Erwartet: Menü und Leiste, keine Spiel-Hooks. Ab 0.3.2: Tasten im offenen Menü (oder in einem Textfeld) erreichen das Spiel nicht, die Maus bleibt beim Spiel; mit Competition Patch wird DirectInput gar nicht angefasst. Log: `...\products\Horizon Host\logs\`. Danach wieder abhaken. Mit TMVS + CenterSpeed zusammen: sag mir, ob beide Overlays laufen.

## 5. Forever über TMLoader: Ereignisse (Entwicklerstand)

Nicht installiert, nur zum Nachsehen, falls ich es später teste. Forever liest jetzt Spielzustand, Karte, Start und Ziel nur lesend aus dem Spiel (einmal pro Bild, kein Hook, nichts wird geschrieben). Das Profil `2.12.0` (verschobenes Abbild) geht jetzt auch, nicht nur `2.12.0-compat`. Noch nie im Spiel gelaufen.

Im Log (`...\products\Horizon Host\logs\`, neueste Datei) prüfen:

1. Beim Start: `game: Forever adapter (...): polling only ...`, davor `gamectl: TrackMania Nations Forever (... image base ..., relocated ...)`. Danach `game: reflection offsets: ...` ohne `MISSING`. Steht dort `MISSING` oder `exe not known to gamectl` / `reflection not available`: Log schicken, dann bleiben die Ereignisse aus.
2. Erste Solo-Strecke starten: Zeilen `game: object class CTrackMania ... = app`, `... = challenge`, `... = solo race`, `... = player info`, dann `game: the local player's info is found through race.TMTargetPlayerInfo` (oder `fallback path`). Steht `a race is running but the local player's info was not found`: keine Start-/Ziel-Ereignisse.
3. Pro Strecke: `event: map loaded` (Name und Medaillenzeiten prüfen, uid ist leer, wenn die Strecke nicht vom Randomizer gestartet wurde), `event: race start` beim Losfahren und bei jedem Neustart (Entf), `event: finish` mit Zeit (gleich der Zeit im Spiel?) und `(new best)` (erste Fahrt und jede schnellere: ja, langsamere: nein).
4. Zielbildschirm: Spielzustand `End of race` im Bar/About, danach wieder `Solo race`. Menü: `Main menu`. Editor und Replay-Ansicht: Zustand `Editor` bzw. `Replay`, keine Start-/Ziel-Ereignisse. Ab 0.3.2 zeigt eine normale Solo-Strecke `Solo race` (nicht mehr `Editor`, obwohl im Log `= puzzle editor` steht), die Testfahrt im Karteneditor weiter `Editor`.
5. Online-Rennen: Zustand `Online race` (0.3.1 zeigte dort `Editor`), Solo-Plugins pausieren. Nichts wird geschrieben.
5a. Tippen im Menü (0.3.2): im Rennen Menü öffnen, in ein Textfeld tippen, Enter und Rücktaste drücken: das Auto darf nicht respawnen. Mit gedrückter Lenktaste das Menü öffnen und loslassen: nach dem Schließen lenkt nichts weiter. Log: `input: the game's DirectInput keyboard is held back while Horizon has it`.
6. Mit Competition Patch geladen: gleiches Verhalten erwartet, Log kontrollieren (keine Hooks, `input: DirectInput not touched on this game`, danach `input: Competition Patch is loaded: Horizon does nothing with the game's keyboard`). Im offenen Menü erreichen dann alle Tasten das Spiel, Tippen in Horizon-Felder geht trotzdem.
7. Randomizer: `play_map_file` startet eine Datei aus dem Hauptmenü (zum ersten Mal auf Forever getestet), `return_to_menu` beendet das Solo-Rennen.

## Horizon Performance (Branch `perf`, Plugin `performance`)

Nur Testkopien (`%USERPROFILE%\Games\TMNF-test`, `TMN-ESWC-test`, `TMS-test`; TMUF optional). Horizon-Build aus `horizon-host-wt-perf\dist` über TM Horizon installieren (Quelle: lokaler Build-Ordner), dann im Horizon-Menü „Horizon Performance“ einschalten (ist neu und daher aus). Was alles bedeutet: `docs/performance.md`. Ergebnisse liegen in `horizon\data\performance\bench\` (Forever: `...\products\Horizon Host\data\performance\bench\`), der Hänger-Log in `...\performance\hangs.log`.

### A. Messen (pro Spiel einmal, ca. 5 min)

1. Spiel starten, Strecke fahren. Fenster „Frame times“ oben rechts: FPS, 1 %/0,1 % low, Ruckler, Grafik.
2. Auf der Plugin-Seite „Count Direct3D calls“ an, eine Minute fahren, wieder aus. Im Horizon-Log stehen alle 30 s `stats:`-Zeilen (Draws, States und wie viele doppelt, Locks, GPU wait, Software-VP-Draws). **Diese Zeilen und die Zeile `d3d: device flags ...` brauche ich von jedem Spiel**, daran entscheide ich, ob der State-Filter überhaupt Sinn hat.

### B. Benchmark: Basis gegen jede Option (pro Spiel, je 3 Läufe)

Gleiche Strecke, gleiche Auflösung, Zählung aus, TMVS aus (oder bei allen Läufen gleich), sonst nichts im Hintergrund.

1. In TM Horizon: Spiel wählen → Leistung → Reiter „Benchmark“ → „Karte wählen“ (eine `.Challenge.Gbx` aus `Tracks\Challenges`, für jedes Spiel eine eigene), Name `baseline`, Läufe 3, „Benchmark starten“. Login wie immer; ab dem Hauptmenü läuft es allein (Karte lädt, Auto steht am Start, 5 s Aufwärmen, 3 × 30 s, zurück ins Menü). Nichts drücken.
2. Spiel beenden. Im Horizon-Menü genau **eine** Option einschalten, Name = Name der Option, wieder 3 Läufe:
   - `limit` – Frame limit auf 10 % unter deinen Basis-FPS (z. B. 300 → 270)
   - `vsync-off` – V-Sync „off“ (nur sinnvoll, wenn das Spiel sonst V-Sync an hat)
   - `filter` – „Skip repeated states“ (nur ohne TMVS-d3d9.dll und ohne Competition Patch wählbar)
   - `finetimer` – Fine timer
   - `nothrottle` – No power throttling
   - `prio` – Priority „above normal“
   - `cores` – CPU cores „performance cores“ (nur bei Intel 12. Gen. oder neuer sinnvoll)
   Danach die Option wieder aus, nächste.
3. Die Vergleichstabelle in TM Horizon zeigt pro Label den Mittelwert und den Unterschied zu `baseline`. Ein Unterschied unter ±3 % ist Rauschen. Mir die Tabelle (Screenshot) und den Ordner `bench` schicken.

Der Benchmark per Hand geht auch: Seite „Benchmark“ → Label, Sekunden, „Start“ (oder Strg+Umschalt+B; derselbe Hotkey bricht eine laufende Serie ab).

### C. Hänger beim Start (TMUF über TMLoader, TMNF/TMUF standalone)

1. In TM Horizon bei TMNF und TMUF: Leistung → Reiter „Start“ → „Nächste Starts aufzeichnen“ an (kein Horizon nötig, nur Beobachtung von außen). Wenn Horizon läuft: „Hang log“ ist standardmäßig an.
2. Normal spielen und abwechselnd TMNF und TMUF starten. Wenn ein Start hängt: warten bis es weitergeht (oder 3 min), dann **beide** Dateien schicken: die neueste `startwatch\…txt` aus TM Horizon und `hangs.log`. Zum Vergleich auch einen normalen Start.
3. Gegenprobe, nur wenn es oft hängt: einmal mit `/noscancache` starten (schaltet den Datei-Cache ab, jeder Start liest dann alle Kopfdaten: wird es dann jedes Mal langsam, ist es der Cache).

### D. Replay-Liste „Refresh“

1. Hang log an. Im Spiel Replays → Refresh drücken, warten. `hangs.log` schicken (Dauer, gelesene MB, Funktion).
2. In TM Horizon: Leistung → Reiter „Replays“ (Replay-Archiv): erst nur ansehen, was verschoben würde; wenn ok, archivieren, im Spiel wieder Refresh. Rückgängig geht mit „Letztes Archivieren rückgängig“.

### D2. Schnelle Track-Listen (Host-Einstellung `TrackIndex`, TMNF/TMUF über TMLoader, seit 0.4.2 Standard an)

Worum es geht: Beim Start und bei „Refresh“ in der Replay- bzw. Track-Liste öffnet das Spiel heute jede Datei unter `Dokumente\TrackMania\Tracks\` neu. Mit der Einstellung holt der Host die Kopfdaten unveränderter Dateien aus einem eigenen Index (`...\products\Horizon Host\data\track-index\headers.bin`). Standard ist an (seit 0.4.2): ohne Eintrag in `host.json` ist es an, `"TrackIndex": 0` schaltet es aus und bleibt aus. Der erste Start bzw. das erste Refresh nach dem Update füllt den Index und ist so langsam wie vorher. Getestet am 06.12.2026: 12090 von 12096 Replays aus dem Index, Refresh 4,9 s -> 2,3 s (warm).

1. **Vergleichswert:** In `%LOCALAPPDATA%\TMLoader\database\TmForever\products\Horizon Host\settings\host.json` `"TrackIndex": 2` setzen (nur messen). Spiel starten, Replays → Refresh, dann Tracks öffnen. Im Log (`...\products\Horizon Host\logs\<neuestes>.log`) nach `index (measure only):` suchen: Zeile `replay list (RefreshFromDisk) N ms`.
2. **An:** Eintrag `TrackIndex` löschen oder `"TrackIndex": 1` (Standard; Horizon › General › Track lists › Fast track lists, gilt ab dem nächsten Start). Spiel starten. Im Log: `index: fast track lists on for ...` und `index: ...headers.bin: N files known`.
3. Replays → Refresh: das erste Mal so langsam wie vorher (der Index wird gefüllt, Zeile `... N new or changed and stored`). Noch einmal Refresh: Zeile `... B from the index (no file opened)` mit B fast gleich der Zahl der Replays, die Zeit deutlich kürzer.
4. Liste prüfen: gleiche Anzahl Replays wie vorher, Namen, Zeiten und Spieler stimmen; ein Replay abspielen; eine Strecke spielen, Geister von PB/Medaillen erscheinen wie gewohnt.
5. Neue Datei: ein Rennen fahren und ein Replay speichern, Refresh: das neue Replay ist da (Zeile `1 new or changed and stored`). Ein Replay in `Dokumente\TrackMania\Tracks\Replays` von Hand löschen, Refresh: es ist weg. Beim nächsten Start im Log `1 files no longer there dropped`.
6. Neustart: Zeile `game file cache refresh (start, dirty folders) N ms`. Erwartet, noch nicht gemessen: viele `from the index` und ein kürzerer Start nach dem Profil (`hangs.log` vergleichen). Das Spiel wartet nicht auf den Index; ist er beim Start noch nicht gelesen, liest das Spiel die Dateien selbst und der Start wird kaum kürzer. Beide Zahlen bitte notieren.
6b. Mit gedrückter Umschalttaste starten (abgesicherter Modus): Log `index: safe mode (Shift at the start): fast track lists off, nothing hooked`.
7. Mit Competition Patch starten: Log `index: Competition Patch is loaded: fast track lists stay off, nothing hooked`, der Schalter im Menü ist grau.
8. Zurück: `"TrackIndex": 0`. Log `index: fast track lists off`. Der Ordner `track-index` kann gelöscht werden.

### E. DXVK (optional, experimentell)

Nur TMNF-test ohne TMVS-d3d9.dll im Ordner: in TM Horizon DXVK an, Benchmark `dxvk` 3 Läufe, wieder aus. Competition Patch und Online: nicht geklärt, nur offline testen.

Zurück: alle Optionen aus (Standard), DXVK aus, Replay-Archiv rückgängig, „Optimieren“ hat für jede Änderung „Rückgängig“.

### F. Cpu/Gpu synchro (0.3.2)

Seite Horizon Performance > Smoothing > „Cpu/Gpu synchro“.

1. Pro Spiel: Die Auswahl zeigt, was das Spiel gerade nutzt (meist „Immediate“). Log: `Cpu/Gpu synchro: Immediate (live switch available)`. Steht dort `no live switch (...)`: Log schicken.
2. Auf „1 Frame“ stellen, Strecke fahren: FPS mit TMVS deutlich höher, Log `Cpu/Gpu synchro: Immediate -> 1 Frame (live)`. Zurück auf „Immediate“: FPS wie vorher.
3. ESWC, Sunrise, Original: nach dem Umstellen steht im Log `Default.SystemConfig.Gbx Immediate -> 1 Frame: saved`, neben der Exe liegt einmal `Default.SystemConfig.Gbx.horizon-backup`. Spiel neu starten: die Auswahl zeigt weiter „1 Frame“, der Launcher ebenso.
4. TMNF/TMUF: Hinweis „This session only“; nach einem Neustart wieder der Wert aus dem Launcher. Mit Competition Patch: Auswahl gesperrt, nichts im Log außer der Startzeile.

## Controller nachträglich erkennen (Branch `controller-hotplug`, Modul `controller-hotplug`)

Nur Testkopien (ESWC, einmal Sunrise). Das Modul ist neu und standardmäßig an. Was es tut: `docs/plugins/controller-hotplug.md`. Ein Gamepad bereithalten.

1. Spiel starten **ohne** Pad. Dann das Pad anstecken: Toast „Controller erkannt: <Name>“, im Horizon-Log eine Zeile dazu. In den Eingabe-Einstellungen des Spiels erscheint das Pad. Belegen, Rennen fahren: Es geht. Wurde das Pad mitten im Rennen angesteckt, gilt die Belegung ab dem nächsten Rennstart (Strecke neu laden).
2. Spiel beenden und neu starten, Pad schon dran: es geht wie früher. Abziehen und wieder anstecken im Rennen und im Menü: Toast, das Pad geht nach kurzer Zeit wieder (spätestens ca. 2 s nach dem Anstecken). Im Log steht, ob das Modul dem Spiel ein neues Gerät geben musste.
3. Pad in einen anderen USB-Port stecken: kann als neues Gerät zählen (neue Belegung nötig). Bitte sagen, was passiert.
4. Im Horizon-Menü das Modul **ausschalten**, Spiel neu starten, ohne Pad starten, Pad anstecken: das Spiel sieht es nicht (altes Verhalten). Wieder einschalten.
5. Eigenständige Version statt des Moduls: `Controller-Hotplug-<Version>-standalone.zip` in einen Testordner entpacken, `Controller-Hotplug-Install.cmd` ausführen (Horizon dort: unser Loader wird `dinput8.chain.dll`). Spiel starten: Toast „Eigenständiges Controller-Hotplug gefunden – Modul pausiert“, derselbe Text auf der Modulseite, `controller_hotplug.log` sagt „ready“, das Anstecken geht trotzdem (jetzt durch die eigenständige Version). Danach `Controller-Hotplug-Uninstall.cmd`: dinput8.dll/dinput8.chain.dll sind wie vorher.
6. Sunrise einmal: dasselbe wie 1. Im Log stehen die Zeilen des Moduls; geht es nicht, die Log-Datei schicken.
7. Online: Login und ein Online-Rennen mit dem Modul an wie gewohnt (es ändert keine Eingaben).

## TM Original (Branch `tmo`)

Nur eine Testkopie des Spiels mit der `TMORIGINAL.EXE` aus dem Online Patch v2 von GreffMASTER (SHA-256 beginnt mit `75e129d7`, 7.883.264 Bytes). Jede andere TM-Original-Exe lehnt der Host ab; im Log steht dann `TrackMania Original, but not the supported exe`. Alles ist bisher nur aus den Adressen gelesen, noch nie im Spiel gelaufen. Das Paket ist `Horizon-Client-<Version>-Original.zip`, Einrichtung wie bei Sunrise (`Horizon-Install.cmd`).

1. Spiel starten (die mitgelieferte dgVoodoo-`d3d9.dll` bleibt im Ordner). Im Log (`horizon\logs\`, neueste Datei) prüfen: Exe erkannt als TM Original, `d3d: device ... hooked`, `overlay: ready ... menu key Insert`, danach die Zeile mit den Original-Ereignissen (Start, Ziel, Checkpoint, Ende des Solo-Rennens: an oder aus).
2. Im Hauptmenü Einfg: Menü und Leiste am oberen Rand erscheinen. Jedes aktive Modul einmal öffnen: Input Display, WR Hunter, TMX Browser, Horizon Performance, Horizon Scripts, Controller nachträglich erkennen. Autosave & Login-Fix ist ab 0.3.0 dabei (Test: Abschnitt „Autosave auf Sunrise und Original“).
3. Ein Solo-Rennen fahren: im Log `event: map loaded`, `event: race start`, bei jedem Checkpoint `event: checkpoint` (Zeit gegen die Anzeige im Spiel prüfen), im Ziel `event: finish`, danach `race end`. Respawn wird nicht gemeldet. Input Display und WR Hunter zeigen ihre Werte.
4. TMX Browser im Hauptmenü: suchen (Seite original.tm-exchange.com), eine Strecke mit „Play“ starten. Sie lädt über die Spielsteuerung des Hosts und geht nur aus dem Hauptmenü.
5. Controller-Modul: Spiel ohne Pad starten, dann das Pad anstecken: Toast, das Pad erscheint in den Eingabe-Einstellungen. Geht es nicht, die Log-Datei schicken.
6. Online-Login: Login-Fix steht auf General an. Anmelden und sagen, ob es ohne die Windows-Internetoptionen (TLS 1.0, Sperrprüfung) klappt; im Log steht, ob der Fix aktiv ist. Das ist noch nicht gegen den Server getestet.
7. Start mit Shift gehalten: keine Plugins (Safe-Modus). Start mit Strg+Shift: Horizon wird gar nicht geladen. Beides im Log nachsehen.
8. Wenn etwas hängt oder abstürzt: die neueste Log-Datei schicken.

## Login-Fix auf Sunrise (Branch `sunrise-login`)

Nur eine Testkopie von Sunrise. Die Hosts-Einträge für game./www.trackmaniasunrise.com dürfen bleiben oder raus (beides muss gehen); in den Windows-Internetoptionen TLS 1.0 und Sperrprüfung wieder auf den Standard stellen.

1. Spiel starten. Im Log (`horizon\logs\`, neueste Datei): `online: fix active ...` und `online: Sunrise master names (game./www.trackmaniasunrise.com) go to 91.121.54.245, Host header kept`.
2. Online anmelden. Im Log: einmal `online: Sunrise master name -> 91.121.54.245 (Host header kept)`, danach `online: HTTPS GET /online_game/... -> revocation check off`. Kein `Host header ... NOT set`.
3. Serverliste öffnen und einem Server beitreten. Klappt es nicht: Fehlernummer aus dem Spiel und die Log-Datei schicken.
4. Login-Fix im Menü (Legacy Essentials) aus, Neustart: im Log `OnlineFix=0`, der Login scheitert wieder mit 12031 (ohne Hosts-Einträge) oder 12157 (mit).

## Autosave auf Sunrise und Original (0.3.0, Modul `eswc-autosave` 2.1.0)

Nur Testkopien. Das Modul ist auf Sunrise und Original neu, alles nur aus den Adressen gelesen, noch nie im Spiel gelaufen. Was es tut: `docs/plugins/eswc-autosave.md`.

1. Sunrise starten. Im Log: `[eswc-autosave] ready: saving the solo race replay after every new best finish ...`. Steht dort `refusing to load: not the supported ... exe`, ist es eine andere Exe: Log schicken.
2. Eine Solo-Strecke fahren und ins Ziel kommen (erste Fahrt = neue Bestzeit). Auf dem Endbildschirm: im Log `[Solo] SAVED (...)`, die Datei liegt in `GameData\Tracks\Replays\My Replays\` als `<Map>(mm'ss''cc).Replay.Gbx`. Im Spiel unter Replays öffnen: sie spielt ab.
3. Eine langsamere Fahrt: nichts wird gespeichert (Modus „New best only“). Auf „Every finish“ stellen, langsamer fahren: wird gespeichert, ohne eine vorhandene Datei zu überschreiben (` (2)`).
4. F9 im Solo-Endbildschirm: speichert den letzten Lauf. Online oder im LAN: F9 tut nichts, nach dem Ziel wird nichts gespeichert.
5. Dasselbe auf Original (Online-Patch-v2-Exe): Schritte 1 bis 4.
6. ESWC einmal gegenprüfen: speichert wie vorher (auch die TMX-Kopie).

## 0.3.1 Oberfläche (Branch `fix-0.3.1-ui`, mit Legacy Randomizer 0.3.1)

1. Input Display einschalten (frische Einstellungen: die Datei `input-display.json` in `horizon\settings\` bzw. bei gemeinsamer Einrichtung in `%APPDATA%\Horizon Client\shared\` vorher wegbenennen). Erwartet: Stil „Arrows“, kein Graph. Mit alter Datei: das bisherige Aussehen bleibt.
2. Im Rennen, Menü zu: nur das Widget selbst, kein Kasten dahinter. Menü auf: Rahmen sichtbar, Widget lässt sich ziehen. Strg+Einfg (Layout): Rahmen und Name wie bei den anderen Widgets.
3. Das Fenster ist genau so groß wie die Anzeige (alle fünf Stile durchklicken, auch „Controller“: Dreiecke links/rechts, Gas oben, Bremse unten).
4. Mit Tastatur fahren: Wheel zeigt keine Pedalbalken, Arrows/Controller blinken nicht mehr. Mit Pad und analogen Triggern: Balken erscheinen nach kurzer Zeit und zeigen Zwischenwerte.
5. Seite von Input Display: oben rechts neben dem Titel der Schalter „Inputs“ blendet das Widget ein und aus. Horizon Scripts: dort Schalter „Clock“ und „Map Info“.
6. Horizon Scripts im kleinen Menü (General › Menu size 60 %): ausgewählte Zeile grau mit orangem Strich links, Knöpfe und Chips brechen um, „24 hours“-Feld und „Format“ ganz sichtbar.
7. General › Menu background auf 50 %: Menü und Dimmung deutlich durchsichtiger; nach Neustart bleibt der Wert.
8. Randomizer starten (ESWC): Clock und Map Info verschwinden, Randomizer-Panels ohne abgeschnittene Texte („Free skip“, „Gold skip“, „Skips 0 (1 free)“). Lauf stoppen: beide Widgets wieder da, an ihrem Platz. Spiel während eines Laufs beenden und neu starten: beide Widgets da. Randomizer › HUD & layout › „Hide Clock and Map Info“ aus: Widgets bleiben im Lauf sichtbar.

Im Log suchen: `[legacy-randomizer] widgets of scripts w-clock-clock- hidden for now` und `... shown again`, `widget "inputs" shown (page header)`.

## Mauszeiger im Horizon-Menü (TMNF/TMUF, Branch `cursor-hold`)

1. TMUF über TMLoader, Hauptmenü: Horizon-Menü (Ins) öffnen, Maus langsam und schnell bewegen, auf Schalter klicken. Der Zeiger bleibt, wo ich ihn hinbewege, und springt nicht zur Fenstermitte.
2. Dasselbe im Editor und in einem Rennen (Menü über dem Rennen), dazu die Leiste oben (Zeiger an den oberen Rand) und ein Modulfenster.
3. Menü schließen: der Spielzeiger funktioniert wie vorher (Editor: Blöcke setzen, Kamera drehen; Menüs des Spiels).
3b. Zeiger an den oberen Rand (Leiste): kein zweiter Zeiger, der in der Bildmitte kreist; der Spielzeiger bleibt stehen, solange Horizons Zeiger zu sehen ist. Ein Klick in das Horizon-Menü löst nichts im Spiel darunter aus (Editor: kein Block gesetzt). Im Log beim Öffnen `input: game keyboard and mouse held back` bzw. `input: game mouse held back`, beim Schließen `back to the game`.
4. Im Rennen die Maus bewegen, bis der Spielzeiger zu sehen ist, dann an den oberen Rand (Leiste) und dort Kreise fahren: es gibt nur einen Zeiger, er bleibt oben an der Leiste und folgt der Maus; nichts kreist in der Bildmitte. Dasselbe im Hauptmenü und im Editor.
5. Im Log: beim Start `input: SetCursorPos waits while Horizon shows its pointer (every module but Horizon, in user32)`. Steht stattdessen `input: pointer gate not in user32 (...)`, hat der Host user32 auf diesem Windows nicht angefasst und nur den Import der exe umgebogen; dann bitte die Zeile schicken. An der Leiste `input: Horizon's pointer in use at x,y of the window ... the game gets no pointer moves` und beim Verlassen `pointer back to the game at x,y`. Steht dazwischen `SetCursorPos(..) from <Modul>+0x... while Horizon shows its pointer: held back`, hat dieses Modul den Zeiger zur Mitte gezogen und wird jetzt gestoppt. Kreist der Zeiger trotzdem: Log und ein kurzes Video schicken.

### Klicks nach dem Ausschalten aller Module mit Fenster (alle Spiele, Branch `cursor-hold`)

1. TMUF, Solo-Rennen oder Hauptmenü: Ins, im Menü Input Display und TMVS (und jedes andere Modul mit Widget) ausschalten. Den Zeiger auf dem Menü lassen und mit Ins schließen.
2. Im Spiel klicken: Menüs des Spiels und der Editor reagieren auf Klicks.
3. Ins wieder öffnen: Das Menü bleibt offen, auch nach mehreren Klicks im Spiel vorher. Mit Esc schließen, nochmal öffnen: bleibt offen.
4. Im Log nach dem Öffnen kein `menu: closed (the menu)` ohne meinen Klick.

## 0.4.3: Replays auf ESWC, Sunrise, Original und Widgets in Aufnahmen (mit TMVS 2.1.1)

1. ESWC, Sunrise, Original: Input Display und WR Hunter an. Replays > einen eigenen Lauf (ein Fahrer) ansehen. Input Display zeigt Lenkung, Gas, Bremse im Takt des Replays; die Run-Widgets (Checkpoints, Respawns, No respawns, Splits) zählen die Checkpoints des Geists mit. Im Log `replay inputs: <Spiel>: replay clock core ... checked` und `replay: plays (replay), ghost found at x s: its inputs shown`. Sunrise/Original zusätzlich im Host-Log `game: a ghost of the app's replay replays: a replay plays` (vorher hieß das "Loading").
2. Dasselbe im Replay-Editor, auch zurückspulen und pausieren: Eingaben und Checkpoints folgen. Ein Replay mit mehreren Geistern: Input Display sagt "No inputs in replay", die Run-Widgets folgen dem gewählten Geist.
3. Eigenes Rennen danach: die Widgets zeigen wieder meinen Lauf, nicht den Geist.
4. TMVS-Video-Export (MP4) eines Replays: Input Display und Run-Widgets im Video, nicht doppelt auf dem Bildschirm. Spiel-AVI mit Codec-Dialog und mit Bewegungsunschärfe (HQ, Motion Blur): Widgets im Video voll deckend, während des Exports auf dem Bildschirm nur einmal.
5. Hi-Res-Foto (gekachelt) mit einem Widget auf "Show in photos": das Widget steht im großen Foto einmal an seinem Platz, in der richtigen Größe, ohne Kachelkanten.
6. Instant Replay (TMVS, nicht "Without HUD"): gespeicherter Clip enthält die Widgets mit "Show in videos".

## 0.4.4: Suche in Track- und Replay-Liste (TMNF/TMUF, Branch `browser-search`)

Worum es geht: Die Replay-Liste des Spiels (Replays und Editoren › Replay bearbeiten) hat keine Suche. Mit **/** öffnet sich jetzt der spieleigene Dialog "Search filter:", nach Ok zeigt die Liste nur Treffer. In der Track-Liste ist **/** schon die eigene Suche des Spiels; sie findet jetzt jedes Wort einzeln, ohne Akzente, auch Dateiname, Autor und Umgebung. Log: `...\products\Horizon Host\logs\<neuestes>.log`, Zeilen mit `browser search:`.

1. **Start (TMNF über TMLoader):** Im Log `browser search: on (TMNF 2.11.26 / TMLoader 2.12.0)`. Steht dort `off: game code not known`, die ganze Zeile notieren.
2. **Replays:** Hauptmenü › Replays. Einmalig erscheint "Press / to search". **/** drücken (deutsche Tastatur: Shift+7 oder Ziffernblock /). Der Dialog des Spiels erscheint. Einen Teil eines Replay-Namens eingeben, Ok. Die Liste zeigt nur passende Replays, oben die Anzahl. Log: `replay list: "..."` und `N entries listed`.
3. **Mehrere Wörter:** **/**, z. B. Spielername und Mapname (`speedy a01`), Ok: nur Replays mit beiden Wörtern. Dann eine Zeit wie `0:45` und ein Wort mit Akzent ohne Akzent (`ecole` für `École`).
4. **Ordner und Flat:** Mit aktiver Suche in einen Ordner wechseln, Flat an und aus, Refresh: die Suche bleibt. Ein Treffer lässt sich öffnen (View), Shoot video und Löschen gehen wie vorher.
5. **Leeren:** **/**, Feld leeren, Ok: alle Replays wieder da. **/** und Abbrechen: Suche bleibt wie sie war.
6. **Replay-Editor:** Editoren › Replay bearbeiten: dieselbe Liste, **/** wie in 2.
7. **Track-Liste:** Spielen › Tracks (und Editoren › Track bearbeiten). **/** öffnet den Dialog des Spiels ("Search filter:"). Zwei Wörter (`a01 race`) und ein Autor-Login: nur passende Tracks. Log: `track list filtered by the game's own search`. Erscheint der Dialog erst kurz verzögert, steht im Log `the game did not open its track search on '/': opened it` (dann kennt die Tastenbelegung des Spiels das / nicht; bitte melden).
8. **Schalter:** Horizon › General › Track lists › Search in lists aus: Log `off (switched off), original code back`, Liste wieder vollständig, **/** in Replays tut nichts. Wieder an: geht ohne Neustart.
9. **Competition Patch:** Mit CP starten: Log `Competition Patch is loaded: off, nothing hooked`, Schalter ausgegraut. Online (Server-Liste) und im Rennen tut **/** nichts.
10. **TMUF:** Dasselbe auf TMUF standalone, falls installiert: Log `on (TMUF 2.11.26)`.
11. **Neueste zuerst:** Horizon › General › Track lists › Newest replays first an: die Replay-Liste springt sofort um, Ordner oben, darunter das zuletzt gespeicherte Replay zuerst. Aus: wieder nach Name. Newest tracks first: gilt beim nächsten Öffnen der Track-Liste.
12. **Layout für die Suchleiste (einmal):** Replays öffnen, die Maus langsam über die vier Ecken des Fensters „Replays“ und über den orangen Titel bewegen. Dann einen Screenshot (ganzes Fenster) und das Log schicken (Zeilen `browser search: layout` und `browser search: pointer`).
13. **Suchleiste in Replays und Strecken:** Replays: im orangen Titel nach „Replays“ ein dunkles Feld „Search“ mit Lupe in der Spielschrift (blaue Schrift wie der Pfad), rechts daneben zwei runde Knöpfe (A-Z, Uhr). Strecken (Editoren > Strecke bearbeiten, Strecke laden): Feld im Titel nach „Verfügbare Challenges:“, vor der Anzahl; ein runder Knopf in der Pfadzeile links vom Würfel-Knopf (zeigt die aktuelle Ordnung, Klick wechselt). Prüfen: sitzt alles genau, verdeckt nichts den Titeltext oder die Anzahl, auch nach Fenstergröße ändern? Tippen filtert nach kurzer Pause, die Anzahl ändert sich; Enter sofort; Esc oder x leert. Während des Tippens tut das Spiel nichts (Enter öffnet nichts, Esc geht nicht zurück). **/** setzt den Cursor ins Feld, auch in der Streckenliste (dort darf der Spiel-Dialog nicht mehr aufgehen; wenn doch, Bescheid geben). Ordnung: Uhr = neueste zuerst, A-Z = Name; in der Streckenliste sofort. Mit offenem Spiel-Dialog, im Horizon-Menü und in anderen Menüs ist die Leiste weg. Log: `bar in <Frame>'s title at ...` und `the game's own list font`. Bitte Screenshots beider Listen.

## Entfernen

`Horizon-Uninstall.cmd` im Spielordner (macht aus `dinput8.chain.dll` wieder `dinput8.dll`), danach den Ordner `horizon` löschen. Oder einfach die Testkopie löschen.
