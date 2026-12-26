# Workout VI

Eine [VISE](https://github.com/letilav0/VISE)-Mod für GTA VI: Wenn Jason oder Lucia ins Gym gehen, trainierst du mit. Die Mod startet auf deinem PC einen kleinen Webserver. Am Handy öffnest du die Adresse im WLAN, machst dieselben Übungen und trackst deine Sätze.

## So läuft es ab

1. Trainiere im Spiel im Gym. Jede Übung landet automatisch in der Web-App.
2. Tippe am Handy auf **Mitmachen**, während du spielst oder bis zu 30 Minuten danach.
3. Mach die Übungen selbst, passe Gewicht und Wiederholungen an und tippe auf **Satz geschafft**. Danach läuft der Pausentimer.
4. Mit **Workout beenden** wandert alles in den Verlauf.

**Level:** *Wie im Spiel* übernimmt das Kraft- bzw. Ausdauerlevel der Figur. Du kannst auch fest Beginner, Fortgeschritten, Erfahren oder Profi wählen. Das Level bestimmt Sätze, Wiederholungen und Startgewicht (abhängig vom Körpergewicht). Später merkt sich die App je Level, was du wirklich gehoben hast.

**Ohne Geräte:** Im Profil lässt sich „Zu Hause, ohne Geräte“ wählen (Standard). Dann wird aus Bankdrücken zum Beispiel Liegestütze.

Die Gewichte sind grobe Startvorschläge, kein Trainingsplan. Im Zweifel leichter anfangen.

## Installation

1. VISE installieren (ABI 1.6 oder neuer, Spiel-Build 1.0.2.1).
2. `workout-vi.asi` in den Ordner `plugins/` neben der `.exe` des Runners legen.
3. Spiel starten. Fragt die Windows-Firewall nach, den Zugriff für **private Netzwerke** erlauben.
4. Die Adresse, z. B. `http://192.168.178.20:8066`, erscheint nach dem Laden kurz oben im Bild und steht in `vise.log`. Am Handy im selben WLAN öffnen.

Port und Bind-Adresse stehen in `workout-vi/config.json` neben der Runner-`.exe`, deine Daten in `workout-vi/data.json`.

Der Server antwortet nur Geräten mit privater IP-Adresse. Ein Passwort gibt es nicht: Wer in deinem WLAN ist, kann die App öffnen. Den Port nicht im Router freigeben.

## Stand der Spielerkennung

Die Mod hängt sich an vier Funktionen, mit denen das Spiel Gym-Besuche meldet: `_STAT_GYM_ENTERED`, `_STAT_GYM_EXERCISE_STARTED`, `_STAT_GYM_EXERCISE_RESULT` und `_STAT_GYM_EXITED`. **Im laufenden Spiel ist das noch nicht getestet.** Name und Argumenttypen stammen aus VISEs Native-Katalog, die Bedeutung der Werte ist dort nicht dokumentiert:

- Kennt die App eine Übung nicht, fragt sie dich einmal und merkt sich die Antwort.
- Die Ergebniswerte (eine Zahl und ein Ja/Nein) werden aufgezeichnet, aber noch nicht als Wiederholungen gedeutet.
- **Profil → Diagnose** zeigt die Rohdaten. Damit lassen sich die echten Übungs-Hashes in `data/exercises.json` eintragen.
- Unter Linux ohne Proton und bei anderen Spiel-Builds gibt es keine Erkennung. Übungen fügst du dann von Hand hinzu.

## Entwickeln

```bash
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Windows-Plugin unter Linux bauen (Ubuntu: `g++-mingw-w64-x86-64-posix`):

```bash
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake
cmake --build build-win
```

`workout-vi-sim` startet die Web-App ohne Spiel. Ein Gym-Besuch zum Ausprobieren:

```bash
sim() { curl -s -H 'Content-Type: application/json' -d "$1" http://127.0.0.1:8066/api/sim; }
sim '{"kind":4,"args":["player_lucia",3,2]}'
sim '{"kind":0,"args":["gym"]}'
sim '{"kind":1,"args":["gym","bench_press"]}'
```

`kind`: 0 Gym betreten, 1 Übung gestartet, 2 Ergebnis, 3 Gym verlassen, 4 Figur (Name, Kraft, Ausdauer).

| Pfad | Inhalt |
| :--- | :--- |
| `src/plugin.cpp` | VISE-Anbindung: Hooks, Level der Figur, Einblendung |
| `src/app.*` | Workouts, Level, Verlauf (ohne VISE und HTTP) |
| `src/server.*`, `src/service.hpp` | Webserver, Zugriffsregeln, Konfiguration |
| `web/`, `data/exercises.json` | Web-App und Übungskatalog, werden ins Plugin eingebettet |
| `third_party/` | VISE-SDK, cpp-httplib, nlohmann/json (alle MIT) |

## Idee für später

**Workout Later:** Übungen aus dem Spiel für einen Besuch im echten Fitnessstudio vormerken. Dort ist der PC nicht erreichbar, die App muss dafür also offline funktionieren und später abgleichen.
