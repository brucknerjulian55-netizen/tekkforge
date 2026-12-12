# Tekkforge 2.0 – Arbeitsauftrag

Ziel: Das ultimative Kick- und Hardtekk-Plugin. Jeder Effekt soll sich anfühlen wie ein eigenes, hochwertiges Plugin, das in Tekkforge eingebaut ist, nicht wie ein einfacher integrierter Effekt. Julian arbeitet visuell: Jeder Effekt zeigt, was er tut (Kurven, Frequenzgänge, Pegel, Verläufe). Vorbild für die Vielfalt ist Serum: mehrere Effekte je Kategorie, jeder mit eigenem Charakter.

Rahmen, der immer gilt:
- Sprache der Oberfläche und Kommentare: Deutsch. Antworten an Julian: Deutsch.
- Laptop von Julian: i5-1135G7, 8 GB RAM, Iris Xe. CPU und RAM im Blick behalten, teure Teile nur rechnen, wenn sie sichtbar oder aktiv sind.
- Alte Presets müssen gleich klingen (Format-Umrechnung in `migrateOldState`, Tests in `Tests/state_test.cpp`).
- Jede Etappe: bauen (Linux lokal), `Tests/engine_test.cpp` und `TekkforgeStateTest` grün, Bilder der Seiten anschauen, auf GitHub pushen (CI baut Windows). Version erst am Ende auf 2.0.0.
- MSVC-Falle: in Lambdas im Konstruktor kein `SafePointer<T> (this)` als Init-Capture in verschachtelten Lambdas. Vorher `safe = SafePointer<T> (this)` in die äußere Lambda.
- Schriftzeichen wie ★ ▶ ↶ nicht als Text verlassen, wenn es wichtig ist: lieber zeichnen (Windows-Schrift Bahnschrift kann sie evtl. nicht).

## Teil A: Gemeldete Fehler (zuerst)

1. **Klicken beim Bass trotz Attack** – erledigt. Ursache: Attack lag vor dem Drive. Die Verzerrung hob das Einblenden wieder an. Jetzt liegt die Attack hinter dem Drive (Kosinus-Rampe). Hinweis an Julian: Der Bass im Kick-Modus hat standardmäßig 36 Halbtöne Pitch-Hüllkurve, das klingt auch wie eine Kick. Für einen sauberen Bass „Pitch Menge“ auf 0.
2. **Waveshaper zeigt keine Kurve** – `FxVisual` für `FX_SHAPER` prüfen, Kurve aus den echten Formeln zeichnen. Im neuen Waveshaper (Teil C) ohnehin große Kurvenansicht.
3. **FX-Kette per Ziehen sortieren geht nicht** – eigenes Maus-Verschieben durch JUCE-Drag-and-Drop ersetzen (`DragAndDropContainer`, Zeilen sind Ziele, Einfügelinie). Dazu Ziehen aus dem Effekt-Browser direkt an eine Stelle in der Kette.
4. **Forge nimmt den Kicks den Druck** – Ursachen: (a) Sättigung drückt die Spitzen, (b) Auto-Gain senkt fest um 0,55 × Drive, (c) die Weichen drehen die Phase und verschmieren den Anschlag. Lösung: Regler „Punch“ je Band (Transienten laufen am Drive vorbei, Erkennung schnell/langsam), Auto-Gain über gemessene Lautheit (RMS rein gegen raus, langsam geglättet) statt fester Formel, Start mit einem Band (ohne Weichen), Option „Phase linear“ für die Weichen ist zu teuer – stattdessen Hinweis und 1-Band-Start. Test: Crest-Faktor (Spitze/RMS der ersten 30 ms) mit Forge-Standard darf höchstens 2 dB unter dem Original liegen.

## Teil B: Gemeinsame Grundlagen für alle Effekte

1. **Live-Daten je Effekt (Probe)**: Für den gerade geöffneten Slot kopiert die Engine Ein- und Ausgang in einen Ringpuffer (`FxProbe`: 4096 Samples je Seite, atomarer Schreibzeiger), dazu Messwerte, die der Effekt selbst meldet (`FxSlot::meter[8]`, z. B. Gain-Reduktion, Pegel je Band, Hüllkurve). Nur der sichtbare Slot wird erfasst.
2. **Analyzer** mit Ein- und Ausgang (Pro-Q-Stil: Eingang grau, Ausgang farbig) für alle Frequenz-Effekte.
3. **Effekt-Browser** statt Popup-Menü: großes Overlay mit Kategorien links, Karten rechts (Name, Vorbild, ein Satz, kleines Symbol). Klick fügt hinzu, Ziehen setzt an eine Stelle der Kette.
4. **Effektseite neu**: Kopf mit Name, Kategorie-Farbe, Bypass, „Zurücksetzen“, Effekt-Presets (pro Effekt eigene Werks-Presets, z. B. „Tekk Bass Dreck“), Ein/Aus-Pegelanzeige rechts (Eingang, Ausgang, Differenz). Darunter die große Ansicht, darunter die Regler in Gruppen.
5. **Werks-Presets je Effekt**: kleine Tabelle `fxPresets(type)` mit Namen und Werten. Menü im Effektkopf.
6. **Oversampling**: läuft global (1x/2x/4x) – reicht. Effekte mit harter Kennlinie sollen trotzdem nicht unnötig aliasen (Anti-Alias-Glättung wo billig, z. B. ADAA erster Ordnung für Hard-Clip).

## Teil C: Effekte – Liste, Vorbilder, Funktionen, Ansicht

Bestehende Typen bleiben (Presets!), werden aufgewertet. Neue Typen werden hinten angehängt. Bis zu 32 Regler je Effekt (`FX_PARAMS`).

### Verzerrung und Sättigung
| Effekt | Vorbild | Kern | Ansicht |
|---|---|---|---|
| **Drive** (FX_DIST) | Serum Distortion, Saturn | 14 Arten: Tube, Soft Clip, Hard Clip, Diode 1, Diode 2, Lin Fold, Sin Fold, Zero-Square, Asym, Rectify, Tekk, Screech, Bit, Downsample. Vorfilter (Aus/LP/HP/BP, Freq, Q), Bias, Drive, Ton danach, Dynamik, Mitte/Seite | Kennlinie mit Punkt am aktuellen Pegel, darunter Wellenform Ein (grau) / Aus (farbig) |
| **Forge** (FX_FORGE) | FabFilter Saturn 2 | Teil A4 plus Pegelanzeige je Band | Bänder mit Drive-Säulen und Pegel |
| **Clipper** (FX_CLIP) | StandardCLIP, KClip | Arten Hart/Weich/Analog/Tekk, Ceiling, Knie, Input/Output, „Transient behalten“, Clip-Anzeige | Laufende Wellenform mit Ceiling-Linien, abgeschnittene Stellen rot, Clip-Zähler |
| **Destructor** (FX_DESTRUCTOR) | Soundtoys Decapitator | 5 Charaktere, Punish, Tone (dunkel/hell), Low Cut, High Cut, Thump | Charakter-Wahl als große Knöpfe, Kennlinie |
| **Waveshaper** (FX_SHAPER) | Kilohearts Shaper, Serum X-Shaper | Kurve mit Punkten und Biegung (wie die Kick-Kurven), Vorlagen, Symmetrie, Drive, Bias, DC-Filter | Große Kurve, Punkt zeigt Eingangspegel live |
| **Bitcrusher** (FX_CRUSH) | Decimort | Bits, Rate, Jitter, Anti-Alias, Dither | Treppen-Wellenform |
| **Tape** (FX_TAPE) | Kramer Tape, Satin | Sättigung, Kopf-Bass (Head Bump), Wow, Flutter, Rauschen, Alter | Frequenzgang plus Spulen-Animation |

### Filter und EQ
| Effekt | Vorbild | Kern | Ansicht |
|---|---|---|---|
| **Filter** (FX_FILTER) | Serum Filter, Volcano | LP/HP/BP/Notch/Peak 12/24, Ladder, Comb+, Comb−, Formant (Vokal-Morph), Drive, Env-Folger, LFO mit Sync | Frequenzgang über Analyzer, Cutoff-Punkt ziehbar |
| **EQ** (FX_EQ) | FabFilter Pro-Q | 6 Bänder, Band hören (Solo), Analyzer Ein/Aus | wie jetzt, plus Ein/Aus-Analyzer |
| **Resonator** (neu) | Kilohearts Resonator | Kammfilter auf Ton oder Akkord gestimmt, Decay, Helligkeit, Mix – macht Kicks tonal | Obertöne als Säulen |

### Dynamik
| Effekt | Vorbild | Kern | Ansicht |
|---|---|---|---|
| **Kompressor** (FX_COMP) | FabFilter Pro-C 2 | Arten Clean/Punch/Bus/Opto, alles bisherige | Kennlinie plus laufender Verlauf (Pegel, Gain-Reduktion) |
| **Multiband** (FX_OTT) | Xfer OTT | 3 Bänder, je Band auf/ab, Tiefe, Zeit | Bandpegel mit Schwellen |
| **Transient** (FX_TRANSIENT) | Kilohearts Transient Shaper | wie jetzt | Laufende Wellenform, Anschlag/Körper eingefärbt |
| **Limiter** (neu) | FabFilter Pro-L | Ceiling, Release, Lookahead, Stil | Verlauf mit Gain-Reduktion |
| **Sidechain** (FX_SIDECHAIN) | LFOTool, ShaperBox | wie jetzt | Kurve mit Abspielposition |
| **Gate** (FX_GATE) | Trance Gate | wie jetzt | Schritte mit Abspielposition |

### Modulation, Raum, Stereo, Werkzeug
| Effekt | Vorbild | Ansicht |
|---|---|---|
| **Chorus**, **Flanger**, **Phaser** | Serum, Soundtoys PhaseMistress | Kammfilter/Notches als Frequenzgang, Bewegung live |
| **Dimension** (neu) | Serum Hyper/Dimension | Stereo-Breite, Stimmen als Punkte |
| **Freq Shift**, **Ring Mod** | Kilohearts | Spektrum Ein/Aus |
| **Delay** | Echoboy | Echos als Säulen über die Zeit |
| **Hall** | Valhalla | Nachhall-Kurve, Raumgröße |
| **Rumble** | Hardtekk-Rumble | Verlauf |
| **Stereo** | Ozone Imager | Vektorskop (Goniometer) live |
| **Utility** (neu) | Kilohearts Utility | Gain, Mono bis, Phase, Pan, DC – Pegelanzeige |

## Teil D: Reihenfolge

1. Teil A (Fehler) + Teil B1 (Probe) + B3 (Browser) + Drag-and-Drop.
2. Verzerrung komplett (Drive, Forge-Fix, Clipper, Destructor, Waveshaper mit Punkten, Bitcrusher, Tape).
3. Filter/EQ (Filter-Arten, EQ-Solo und Analyzer, Resonator).
4. Dynamik (Kompressor-Ansicht und Arten, Multiband-Ansicht, Transient-Ansicht, Limiter).
5. Modulation/Raum/Stereo/Utility (Ansichten, Dimension, Utility, Vektorskop).
6. Werks-Presets je Effekt, Effektkopf mit Pegeln.
7. Alles prüfen, Bilder, 2.0.0 veröffentlichen.

## Fortschritt
- [x] A1 Attack hinter Drive
- [x] A2 Waveshaper-Kurve
- [x] A3 Drag-and-Drop
- [x] A4 Forge-Punch
- [x] B1 Probe
- [x] B3 Browser
- [x] Verzerrung
- [ ] Filter/EQ
- [ ] Dynamik
- [ ] Modulation/Raum/Stereo/Utility
- [ ] Effekt-Presets und Effektkopf
- [ ] Release 2.0.0
