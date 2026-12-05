# Walker (Amiga, 1993) — natív port terve

Eredeti adatok (csak olvasásra): `D:\ai\visszaforditasok\Walker Amiga\WalkerCrunched\data\`
Munkakönyvtár (forrás, eszközök, generált C, build-köztes fájlok, jegyzetek): `D:\ai\workdir\walker-amiga\`
**Kész, indítható build (exe + futtatáshoz szükséges fájlok): `D:\ai\compiled\Walker Amiga\`** — a build
kimenete eleve ide megy (vagy a build végén ide másolódik); ide csak a kész eredmény kerül.

**Cél:** natív Windows-program (C + SDL2), **futásidejű emuláció nélkül**: sem 68k-CPU-interpreter, sem
regiszterszintű Amiga-chip-emuláció. A program az eredeti, telepített adatfájlokat olvassa, de a játék
grafikáját és hangját nem tartalmazza.

---

## 1. Amit eddig tudunk (2026-11-22)

### Kicsomagolás — kész
- `src/rnc.c`: saját RNC ProPack 1 dekóder Walker-titkosítással és kulcskeresővel. A natív program is ezt használja.
- `tools/rnctool.exe`: mind a 25 fájl CRC-helyesen kicsomagolva `raw/`-ba, a beágyazott blokkok (kulcs 0x0016) is.
- **A kulcsok a kódban vannak:** a betöltő (`Walker`) és a `gmanager.ppp` `move.w #kulcs,d0` + `bsr unpack`
  utasításokkal adja át őket, így a natív betöltő ugyanezt a táblát használhatja.

### Indulási lánc és memóriatérkép
| lépés | mi történik |
|---|---|
| WHDLoad slave | `boot` → $10000, foltozza, majd a `Walker` betöltőt; joystick/CD32-pad, billentyűzet-foltok |
| `Walker` | önmagát $60000-ra másolja, kikapcsolja az OS-t (SP=$80000), betölti: `gmanager.ppp` (kulcs 2686) + `.ppd` (2037) folytatólag, `gmanager.ppc` (21e2) → **$1000** (chip), majd ráugrik |
| `gmanager.ppp` | játékkezelő: menü/játék/végefilm modulok betöltése és indítása |
| modul `.ppp` + `.ppd` | **a gmanager vége után** (gmanager+$71E8, public RAM), a `.ppd` közvetlenül a `.ppp` után |
| modul `.ppc` | **$7000** (chip) — innen jön a HANDOFF „0x7000-es bázisa” |

### Hol van kód (68k)
| fájl | szerep | méret |
|---|---|---|
| `gmanager.ppp` | játékkezelő, fájlbetöltés, megszakítások | ~29 KB |
| `nwalker.ppp` (+ `.ppd` eleje) | játékmotor: mech, blitter-rutinok, HUD | ~24 KB + kódrészek a `.ppd`-ben |
| `nwlev1–4.ppp` | **pályánként saját kód** (ellenségek, események) + pályaadat | 4 × ~80–93 KB (vegyes) |
| `frontend.ppp` | menü | 13 KB |
| `speech.ppp` | beszédlejátszó | ~35 KB kód + minták |
| `logo.ppc`, `gameover.ppc`, `ends.ppc/.ppp` | intro, game over, végefilm (kód a chip-blokk elején) | kicsik |

A modulok **pozíciófüggetlenek**: adatot `movea.l #off,a0 / lea (pc,a0.l),a0` mintával érnek el
(a `.ppd` a `.ppp` folytatása), a motorrutinokat ugrótáblán át hívják (`jsr (a2)`).

---

## 2. A megközelítés

A játékmenet (mech-mozgás, célzás, fegyverhő, ellenségek 4 pályán) túl nagy ahhoz, hogy a kinyert
grafikából „ránézésre” újraírjuk. A mech színes grafikája és a pályatérkép is csak a kódból derül ki.
Ezért **a kódot fordítjuk át**, nem találgatjuk:

1. **Statikus fordító (68k → C), egyszer, fejlesztéskor.** Egy saját eszköz a disassemblált 68k
   rutinokat C függvényekké alakítja (regiszterek = C változók, a memória egy bájttömb). A kimenet
   rendes, natívan fordított C kód; futás közben nincs utasítás-értelmezés.
   - A kódkeresés követi a vezérlést (belépési pontok, ugrótáblák, `jsr (a2)` célok), nem lineáris.
   - Ismert csapdák: a `nwalker.ppd`-ben futás előtt bemásolt kód (0x6000, kibontott `move.l`
     másoló) → kézzel `memcpy`-ra cseréljük; az önmódosító részeket egyenként kezeljük.
2. **A hardverhozzáférések natív függvényekre cserélése, rutinszinten.** Nem a regisztereket
   emuláljuk, hanem az őket használó rutinokat írjuk át:
   - blitter-rutinok (`blit_bob`, `blit_erase`, `blit_or` stb.) → C sprite-rajzolás
   - copperlista + kijelző → natív képernyő-összeállító (dual playfield, sprite-ok, soronkénti színek)
   - Paula-hangkezelés → SDL-hangkeverő
   - CIA/billentyűzet/joystick → SDL-bemenet
   - lemez-/fájlbetöltés → fájl olvasása + `rnc_unpack`
   - megszakítások (VBlank, copper, audio) → a főciklusból, képkockánként hívott függvények
3. **Takarítás modulonként.** A generált C függvényeket egyenként átnevezzük és olvasható C-re írjuk
   (struktúrák, értelmes nevek). Végül eltűnik a „68k-regiszter” réteg, és tiszta C motor marad.

### Mérföldkövek
| # | cél | ellenőrzés |
|---|---|---|
| M0 | ✅ saját RNC-dekóder, kicsomagolás, modultérkép | CRC-k OK |
| M1 | ✅ vezérlésfolyam-alapú disassembler + a 68k→C fordító első változata (lásd 3. pont) | generált C lefordul; utasításszemantika differenciális teszttel ellenőrizve |
| M2 | ✅ natív keret: SDL2-ablak, betöltő, képernyő-összeállító; **címképernyő és game over** látszik (lásd 4. pont) | Psygnosis, DMA Design, WALKER cím: 0 eltérő pixel; game over háttér: 0 eltérő pixel |
| M3 | ✅ `frontend` (menü) futtatható, egér/billentyűzet/kontroller, sprite-ok (lásd 5. pont) | menü → F1 → az első pálya (Berlin 1944) betölt és fut |
| M4 | ◐ `nwalker` + első pálya (Berlin 1944 = `nwlev4`): **játszható** — mech, séta, görgetés, ellenfelek, lövés, pontszám, HUD (lásd 6. pont) | teljes végigjátszás és halál → game over még nincs ellenőrizve |
| M5 | 2–4. pálya, `speech`, végefilmek, hang | teljes játék |
| M6 | takarítás tiszta C-re, beállítások (ablak/teljes képernyő, skálázás, billentyűk) | — |
| M7 | felbontás / megjelenítés: az ablakot kitöltő **egész számú** (integer) skálázás, nem nyújtás (`SDL_RenderSetIntegerScale`; a kezdő skála a képernyőhöz igazítva; a használaton kívüli fekete keret levágása megfontolandó) | az ablak mérettől függetlenül éles, torzítatlan kép |

---

## 3. A fordító (M1, 2026-11-22)

| fájl | szerep |
|---|---|
| `tools/recomp/m68k.py` | saját 68000-dekóder, strukturált operandusokkal (a capstone-nal hosszra egyeztetve; a 68000-hoz híven figyelmen kívül hagyja a bővítőszó 8–10. bitjét) |
| `tools/recomp/layout.py` | modulok betöltési címei (`G` = gmanager bázis, választható, mert a kód PIC; most `$201000`), ismert belépési pontok |
| `tools/recomp/recomp.py` | vezérléskövető feltárás + C-generálás. `recomp.py --out gen gm gameover logo ...` |
| `tools/recomp/coverage.py` | lefedettség: mely bájtokat érte el a feltárás, rések listája |
| `tools/recomp/difftest.py` | utasításszemantika-teszt: véletlen utasítások, a generált C vs. független referencia-CPU (unicorn, csak teszteszköz) |
| `tools/bcdtest.c` | BCD-segédek kimerítő tesztje érvényes operandusokon |
| `src/rt/rt.h`, `src/rt/cpu.c` | futtatókörnyezet: regiszterek (globálisak), memória (16 MB, big-endian), SR, shift/osztás/BCD, cím→függvény dispatch |
| `src/rt/hw_stub.c` | M1-es helykitöltő a hardverréteghez (M2-ben natív megvalósítás váltja) |

**Hogyan fordít:**
- Egységek: `gm` (mindig betöltve) + cserélhető modulok (ugyanazokra a címekre töltődnek). A modulból a
  `gm`-be és a modulon belül közvetlen C-hívás; a `gm`-ből a modulterületre és minden számított hívás
  `rt_call()`/`rt_jump()` (cím → függvény, bináris keresés az egységek tábláiban).
- Feltárás: belépési pontok + `bsr`/`jsr`, konstans-terjesztés (`lea`, `movea.l #`, PIC-minta
  `movea.l #off,a0 / lea (pc,a0.l),a0`) a `jsr (an)` / `jmp (an)` célokhoz; kivételvektor-telepítés
  (`move.l an,$6c` stb.); `bra.w`-ugrótáblák → függvényen belüli `switch`; függvénymutató-tárolás
  (`lea x(pc),a3 / move.l a3,8(a2)` — a gm szolgáltatástáblája) → „gyanús” belépési pont, amely csak
  akkor marad meg, ha tisztán dekódolható és nem adatszerű (nulla szó, `illegal` stb.).
- Jelzőbitek: függvényen belüli + függvények közötti (belépéskor élő bitek) élősségvizsgálat, csak a
  később ténylegesen olvasott bitek számítódnak.
- Hívás: a visszatérési cím a 68k-verembe is bekerül (`PUSH_RET`), `CHECK_RET` jelzi, ha egy rutin a
  saját visszatérési címével trükközik. Visszafelé ugrásnál `POLL()` — itt kapják meg a vezérlést a
  megszakításkezelők (VBlank stb.) natívan, képkockánként.

**Eredmény:** `gm`, `gameover`, `logo`, `frontend`, `nwalker`, `ends` → C, `gcc -Wall -Wextra` figyelmeztetés
nélkül fordul. Lefedettség: frontend 99%, nwalker.ppp 97%, ends 99%, gameover 98%; a `gm` 54%-a, de a
gmanager.ppp nagy része adat (táblák, paletták 0x8F6–0x3076), a maradék holt kód (a hiányzó
`platform`/`plev` modulok betöltői) vagy futásidőben derül ki.

**Ellenőrzés:** `difftest.py` — 4000 + 20000 + 30000 véletlen utasítás; minden eltérés vagy a fordító
javított hibája volt, vagy a referencia ismert hibája (QEMU: memória-ASR/LSR felcserélve, memória-ASL V-bit,
MOVEM -(An) 68020-as viselkedés, érvénytelen BCD). Az érvényes BCD kimerítően ellenőrizve (80 400 eset).

**Nyitott (M2-től):**
- A `nwalker.ppd`-ben sok `bsr/rts`-láncból álló, kibontott kódblokk van (`610000344e75…`), táblán át
  hívva — **valószínűleg kódba fordított sprite-ok** (ez magyarázhatja, miért nem találta a HANDOFF a
  mech színes bitsíkjait). Feltárásukhoz a hívó táblákat kell értelmezni.
- Pályamodulok (`nwlev1–4.ppp`) betöltési címe és belépési pontjai; `speech.ppp`.
- Futásidejű hiányzó célok: az `rt_call` ismeretlen címnél megáll és kiírja → belépési pontként felvesszük.

---

## 4. Natív keret (M2, 2026-11-22)

**Build:** `./build.sh` (fordító + gcc) → **`D:\ai\compiled\Walker Amiga\walker.exe`** + `SDL2.dll` + `data\`
(az eredeti adatfájlok másolata). `./build.sh --no-recomp` csak a C-t fordítja.
Indítás: `walker.exe [--scale n] [--start gameover]`; Space/Ctrl = tűz, F12 = képernyőkép (`screenshots\`), Esc = kilépés.
Fejlesztői kapcsolók: `--trace`, `--frames n`, `--shot-every n --shot-dir d`, `--learn fájl`. A futtatások a munkakönyvtárból indulnak.

| fájl | szerep |
|---|---|
| `src/main.c` | SDL2-ablak, bemenet, a `Walker` betöltő kiváltása (gmanager kicsomagolása G-re/$1000-re, regiszterek), `--start gameover` |
| `src/hw.c` | egyedi regiszterek, CIA (tűzgomb, **időzítők** — a zene CIA-B megszakítással megy), megszakítások kézbesítése, valós idejű 50 Hz-es frame-óra (313 sor) |
| `src/display.c` | copperlista futtatása soronként a sugárral együtt + bitsíkok → RGB (lores 1–6 sík, HAM6, EHB, dual playfield) |
| `src/blitter.c` | blitter-műveletek azonnal C-ben (area mód: eltolás, maszkok, csökkenő irány, kitöltés) |
| `src/native_gm.c` | a gm floppy-rutinjainak natív cseréje: DOS-diszpécser ($51DA, fájlbetöltés) és RNC-kicsomagoló ($61FA) |
| `tools/verify/ref_screens.py` | független referencia-renderelés a copperlistából + pixel-összevetés |
| `learn.sh` | futásidejű belépési pontok gyűjtése: futtat → ismeretlen cél → `entries_learned.txt` → újrafordít, amíg van új |

**A fordító új képességei (M2 közben):** natív rutincsere (`layout.REPLACE`); szavas eltolástáblás ugrás
(`move.w T(pc,dx),dy / jmp B(pc,dy)`, a zenelejátszóban); **futás közben átmásolt kód felismerése** (a logo
80 bájtot másol a szabad memóriába és ott futtatja — a dispatch a bájtok alapján a lefordított eredetit futtatja,
pc-relatív kódnál figyelmeztet); modulterületek (`.ppp` terület / `.ppc` chip-terület) külön követése — a régi
kód addig válaszol, amíg felül nem írják; a kicsomagoló a kulcsból azonosítja a modult.

**Ami fut:** intró (Psygnosis → DMA Design → WALKER cím, 60 s), háttérben a menü betöltése, majd a frontend
attract módja (városi intró, „PRESS FIRE TO START”, TOP WALKERS, stáblista „Version 5.00”); `--start gameover`
a game over képernyőt mutatja.

**Ismert hiányok (M3-tól):**
- **Hardversprite-ok** nincsenek rajzolva → a „PRESS FIRE TO START” felirat hiányos (valószínűleg sprite).
- **Hang (Paula)** nincs: a zenelejátszó fut, a regisztereket írja, de nem szól.
- Bemenet: csak a tűzgomb; joystick-irányok és billentyűzet (CIA-A soros port) még nincs.
- Blitter line mód nincs (figyelmeztet, ha használják); hires kijelző nincs.
- A busy-wait ciklusok miatt egy CPU-mag 100%-on fut (később: alvás a VBlank-várakozásban).

---

## 5. Menü, bemenet, sprite-ok (M3, 2026-11-22)

**Irányítás** (az eredeti szerint, `Instructions`): egér = célkereszt, bal gomb = tűz, jobb gomb = célpont
rögzítése; Z/X vagy ←/→ = a Walker mozgatása; menüben F1 = Easy, F3 = Arcade, F5 = beszéd.
A natív portban: az első kattintás befogja az egeret, **F11** elengedi/befogja; F12 = képernyőkép;
Alt+F4 vagy az ablak bezárása = kilépés; minden más billentyű az Amiga-billentyűzetre megy (fizikai helyzet
szerint, Insert = Help). Játékvezérlő: a 2. port joystickja (D-pad, A = tűz, B = 2. gomb).

| fájl | új |
|---|---|
| `src/display.c` | hardversprite-ok: 8 csatorna, sprite-DMA állapotgép (POS/CTL → adatsorok → következő sprite ugyanazon a csatornán), csatolt sprite-ok, BPLCON2 szerinti prioritás |
| `src/input.c` | billentyűzet → CIA-A soros port (raw kód, SP-megszakítás), egér → JOY0DAT számlálók + CIA PRA bit 6 / POTGOR bit 10, kontroller → JOY1DAT, `--press KÉPKOCKA:GOMB[:HOSSZ]` szkriptelt bemenet |
| `src/hw.c` | billentyűsor, POTGOR gombok; üresjárati alvás (250 µs-os nagy felbontású időzítő, ha a játék ugyanazon a várakozó cikluson pörög) → ~16% CPU egy magon |
| `src/main.c` | **`--fast`**: determinisztikus virtuális óra (a program saját haladásához kötve) — megismételhető és ~8× gyorsabb tesztfuttatás; `--dump-at`, `WALKER_DUMP` (memóriakép hibánál) |

**A fordító és a dispatch új képességei:**
- **Memóriatérkép** a két rekesz helyett: minden kicsomagolt fájl (`.ppp/.ppd/.ppc`) bejegyzi a címtartományát;
  az átfedő régit levágja (a pálya `.ppp` 8 bájttal belelóg az `nwalker.ppd` végébe!). A kicsomagoló a
  modult **kulcs + méret** alapján azonosítja (a pálya beágyazott blokkjai is 0x0016-os kulccsal mennek).
- **Pályaegységek** (`nwlev1–4`): `.ppp` @ G+$69200 ($26A200), `.ppc` @ $19B00; szülőjük az `nwalker`
  (közvetlen hívás a motor rutinjaira).
- **Futásidőben kitöltött ugrótábla:** a pályafájlban nullázott rések vannak, amelyekbe az nwalker induláskor
  `jmp $abs` utasításokat ír (a pályakód „importtáblája”). A fordító a nulla bájtos célokat résnek veszi
  (számított hívás), a dispatch követi a `jmp abs.l/abs.w`, `bra.w` utasítást.
- A `learn.sh` 19 körben 22 futásidejű belépési pontot gyűjtött (`tools/recomp/entries_learned.txt`),
  főleg az `nwalker.ppd` `jmp`-tábláiból.

**Állapot:** intró → (60 s) → menü attract → egérkattintás → F1/F3 menü → **F1: Berlin 1944 pálya betölt
és fut** (háttér, HUD: „GUN TEMP”, „Area Clear”, „LOCK OFF”, „SHIELD”, célkereszt-sprite).

**Nyitott (M4):**
- **A mech nem látszik** a pályán — valószínűleg a `nwalker.ppd` kódba fordított sprite-jai / futásidejű
  kódja kell hozzá (HANDOFF 8. pont); a pálya még nem kap játékbemenetet a tesztben.
- „PRESS FIRE TO START” felirat egyes betűi hiányosak a HAM-címképen (animált felirat; blitter-hibának
  nem tűnik, valódi géppel/emulátorral kellene összevetni).
- Hang (Paula) még nincs; az eredeti 60 s-os címképernyő-várakozás megmaradt (a WHDLoad-telepítő vette ki).

---

## 6. A mech és a játékmenet (M4, 2026-11-22)

**A HANDOFF nyitott kérdése megoldva: a mech hardversprite-okból áll.** A copperlista a 0x73. sorban mind
a 8 sprite-ot beállítja (SPRxPOS/CTL közvetlen írásával, majd SPRxPT a puszta képadatra): 4 csatolt pár =
64 pixel széles, 15 színű mech, a sprite-színeket szintén a copper tölti. A HUD (pontszám, TEMP/SHIELD sáv,
életek) a 0x23–0x33. sorban ugyanígy sprite. Ezért nem voltak a mech színes bitsíkjai a fájlokban: sprite-adatként
futás közben állnak össze. → `display.c`: `sprite_reg_write()` (POS/CTL írás = helyzet + magasság, a DMA a VSTART-tól
olvassa az adatsorokat; CTL írás lekapcsol, DATA írás kézi módban élesít).

**Játékmenet (szkriptelt tesztekkel ellenőrizve):** a mech jobbról érkezik, Z/X-re sétál (lépés-animáció),
a háttér görget, ellenfelek jönnek (vonuló gyalogosok), „DANGER”/„AREA CLEAR” — a leírás szerint a játék csak
megtisztított szakasz után halad tovább, így a görgetés ellenfelek jelenlétében megáll. Lock-on (jobb gomb) +
sorozat (bal gomb) → a pontszám nő (002000 egy 20 000 képkockás tesztben). Az első pálya „Berlin 1944”, ami
a fájlok közül az `nwlev4`.

**Új fejlesztői eszközök:**
- `--headless` — ablak nélküli futás (a tesztek és a `learn.sh` így futnak); `--trace2` (copper-mutatók írása)
- `--move KÉPKOCKA:DX:DY:HOSSZ` — szkriptelt egérmozgás; a `--press` korlát 4096
- `tools/scenarios/play1.sh`, `fight1.sh` — szkriptelt játékmenetek (argumentumlistát írnak ki)
- `build_smc.sh` → `build/smc/walker_smc.exe`: **önmódosító kód detektor** (lefordított utasításba írás; kilépéskor
  csak a még betöltött modulok találatai) + **figyelőpont** (`WALKER_WATCH=címhex`), `WALKER_DUMP=fájl` (16 MB kép kilépéskor)
- `WALKER_OUT=build/dev ./build.sh` — fejlesztői build a `compiled` mappa helyett (ha az épp fut)
- a fordító egységenként kiírja a lefordított utasítások címtartományait (`rt_code_<unit>`)

**Ellenőrzések:** a jelzőbit-optimalizált és a mindent-számoló változat a játékmenetben is képkockára azonos; önmódosító
kód a betöltött modulokban nincs (a modulok egymásra töltése nem az). A másoltkód-felismerés szigorítva: modul saját
területén pc-relatív rutinra nem készül alias (két `nwalker.ppd`-rutin téves aliasa okozott korábban hibát).

**Később hozzáadva:**
- **Intró-átugrás** (mint a WHDLoad-változatban): a WALKER címképnél, amint a menü betöltődött, egérgomb vagy
  kontroller-A → a logo képkockaszámlálóját ($7A66) 60 mp-re állítja (`main.c: intro_skip`).
- Hibaablak ismeretlen kódcímnél + automatikus `learned_entries.txt` az exe mellett; a `build.sh` beolvasztja.
- `lea tábla(pc),a0 / adda.w d0,a0 / jmp (a0)` ugrótáblák (`bsr.w x / rts` 6 bájtos elemek) felismerése:
  a fordító „ismert bázis + index” regisztert követ → az `nwalker` lefordított kódja 7 439 → 16 677 utasítás.

**Nyitott:**
- Halál → életvesztés → game over, pályavégek és a 2–4. pálya (LA 2019, Közel-Kelet, 2420) még nincs bejárva
  (szkripttel nehéz célozni; kézi játékkal ellenőrizendő, közben `--learn`-nel gyűjthetők a hiányzó belépési pontok).
- Hang (Paula) még nincs — M5.

### Kockázatok
- **Időzítés:** a játék a VBlankhez/raszterhez igazodik; a fő ciklust ehhez kell kötni (50 Hz PAL).
- **Kód-adat keveredés** a pályafájlokban: a vezérlésalapú disassembler a válasz, de lesznek kézi javítások.
- **Összehasonlítási alap hiánya:** ha van WinUAE + Kickstart + WHDLoad, sokat gyorsít (képernyő- és
  memóriadumpok összevetése). Nélküle is megy, de lassabban.

## Későbbi kiegészítések (2026-11-22)
- **Intró-turbó:** bármely billentyű/egérgomb/kontroller-gomb a Psygnosis/DMA képernyők alatt virtuális órára kapcsol
  (mint a `--fast`), amíg a frontend be nem töltődik; utána automatikus címoldal-átugrás (1 kattintás = menü).
- **Cheat (F9 vagy `--cheat`):** `$20FD70` = fegyverhőmérséklet (360 hideg, 0 leállás), `$20FD78` = pajzs (74 tele).
  Csak akkor írja, ha nwlevN betöltve (`$26A200`). Az élet-változót nem találtam meg (a HUD csak váltáskor rajzolja újra);
  tele pajzzsal nem lehet meghalni. Debug: `WALKER_POKE="frame:addr:val,..."` szóírás adott frame-en.
- Tanult belépési pontok: nwlev4 $2745C8, $272B06.
- **2–4. pálya (2026-11-24):** `WALKER_LEVEL=1..4` (teszt) a nwlev4 helyett a megadott pályát tölti be, a saját RNC-kulcsával.
  Mind a négy pálya betölt és fut (LA 2019, Közel-Kelet, 2420 képernyőképpel ellenőrizve); tanuló futtatás
  30000 frame, mindkét irányba, cheattel: nincs új ismeretlen cím. Halál → game over szkripttel nem volt kiváltható
  (az ellenfelek nem találják el a szkriptelt mechet) — élő játékban kell ellenőrizni.
- **M5 hang (2026-11-24):** `src/audio.c` — natív Paula: 4 DMA-csatorna (LC/LEN/PER/VOL, DMACON-bitek, csatornánkénti
  megszakítás blokk végén), kimenet SDL-be (44,1 kHz sztereó, Amiga-panning kis áthallással), `--wav fájl` (teszt: a mix
  WAV-ba, headlessben is) és `--mute`. A hang az emulált órához igazodik (`audio_run` az `rt_poll`-ból); turbó/`--fast`
  alatt nincs kimenet. Ellenőrzés: az intró és a játék hangja tónusos (harmonikusok), nem zaj. Hallás szerinti
  hangminőség (nearest-neighbour mintavétel), `speech` (beszéd), ADKCON-moduláció még nincs.
- **speech + ends (2026-11-24):** a `speech.ppp` (beszéd) a gm `a2` pufferébe töltődik ($100000, chip RAM; `--nospeech`
  kikapcsolja), külön `speech` egységként fordul (59 mondat-belépő a fájl elejéből). `--start ends` közvetlenül a végefilmre
  ugrik (gm+$1F6); 20000 frame tanuló futtatás hiba nélkül. Halál → game over → intró: élő játékban igazolva.
- **Intró-turbó javítás:** az intró első 2 mp-ében érkező gombnyomás nem gyorsít (a game over utáni tűzgomb miatt túl
  gyors volt az animáció).
- **Intró-átugrás újra (2026-11-24):** a számláló előreugratása a címoldal után lejátszódó „robot-szemből nézett utca / kifutó
  ember” animációt egy pillanatra nyomta össze (minden várakozás alatt ütemezett esemény egyszerre esedékes lett). Most a
  gombnyomás a játék óráját gyorsítja (turbó), amíg a 60 mp-es címoldal-várakozás le nem telik; az animáció így a saját
  tempójában fut (a természetes futással azonos ütemű: ~400 képkocka mozgás).
- **Időalap: 68k ciklusidő (2026-11-24).** Az utcajelenet (robot-szemből nézett animáció a címoldal után) túl gyors volt,
  mert az eredetin a sebességét a CPU/blitter munkaideje adta (a ciklus csak vblankra vár), natívan viszont a munka
  „nulla idő” volt. Megoldás: a fordító minden alapblokk végén hozzáadja a blokk becsült 68000-ciklusköltségét
  (`cyc_cost` a `recomp.py`-ben, ±10–15%) az `rt_cyc` számlálóhoz; a blitter a csatornák szerinti DMA-időt adja hozzá.
  A `platform_time()` = `rt_cyc / 7,09379 MHz` — ebből megy a képkocka-óra, a CIA és a hang. Valós időben a
  `platform_sync()` altat, ha a program órája a falióra előtt jár; `--fast` és a turbó egyszerűen nem vár.
  `--cpu N` szorzó (1 = Amiga 500). Mérés: az utcajelenet most ~250 képkocka, ~17 kép/mp (előtte pár képkocka);
  a játék fő ciklusa (3 vblank/lépés) a tesztben mindig belefér a 3 képkockába, a játékmenet sebessége nem változott.
  A szkriptek időzítése +300 képkocka (`tools/scenarios/shift.awk`).
- **Vibrálás javítása (2026-11-24).** A ciklusidőre váltás után a kép vibrált (menü, játék): a biztonsági pontok
  (POLL) csak minden 64. visszaugrásnál engedték a hardveroldalt utolérni, ami az új időalappal akár 260 rasztersornyi
  ugrás lett; a képkockahatáron átnyúló ugrásnál a copper a bitplane-mutatókat (15. sor) a vblank-kezelő puffercseréje
  ELŐTT olvasta be → egy képkockára a rajzolás alatt álló puffer látszott. Javítás: (1) POLL akkor hív `rt_poll`-t, ha
  ~fél rasztersornyi ciklus eltelt (`rt_poll_at`); (2) a fordító POLL-t tesz minden rutin elejére és ~400 ciklusnyi
  egyenes kód után; (3) a blit ideje nem a programot állítja meg, hanem a blitter „foglalt” (DMACONR) addig, így a
  megszakítások közben is időben futnak. Mérés: képkockánként legfeljebb 2 sornyi ugrás (előtte 30–260).
  Debug: `WALKER_PROF=<hex>` képkockánként kiírja a legnagyobb ugrást; `WALKER_WATCH_SKIP`.
- **Életszám (2026-11-24):** a számláló a `$2076FE` (gm+$66FE), a HUD bal felső kék ikonjai (korábban „szerencsés” jelöltként
  a 3→2 változás adta). Tesztelve: `WALKER_POKE 2076fe:3|1` → 3 illetve 1 ikon. Az F9 cheat most ezt is tartja (>=3).
  F10 (dev build): memória-pillanatkép a `build/snap` mappába.
- **M7 skálázás (2026-11-24):** egész számú skálázás (`SDL_RenderSetIntegerScale`). Pályán az ablak csak a játék
  által rajzolt területet mutatja (framebuffer 33,8 – 311×216, mind a 4 pályán mérve), máshol a teljes 352×288-at;
  az ablak mérete a mutatott terület pontos egész többszöröse (a legnagyobb, ami a kijelzőre fér; `--scale n` fix),
  képernyőváltáskor átméreteződik (maximalizált/teljes képernyős ablaknál nem — ott marad keret).
- **Pályaváltás javítása (2026-11-24):** a betöltő 4 ellenőrző bájtot ad át a gm-nek a veremben (a másolásvédelmi kulcsból,
  `$75CE90E2`); a gm pálya után a pálya eredményét ($80) a 2. bájttal veti össze, eltérésnél game over. Most d1=$0080.
  Nyitott: az 1. pálya végi vonat hiányzik (felhasználói jelzés, YouTube-kép alapján).

## Mentés / visszatöltés (F6 / F7) — 2026-11-25
- `src/state.c`: egy mentési hely (`walker.sav` az exe mellett). A pillanatkép: a `GSTATE`-tel jelölt változók (68k regiszterek, custom chipek, CIA, copper, sprite-ok, hangcsatornák, framebuffer; a `.data$gst_a..z` szakaszban), a nem nulla 68k memórialapok és a játék natív verme.
- A visszafordított kód hívási lánca a natív C vermen van, ezért a játék rögzített címen lévő saját vermen fut (0x600000000), a MEM is rögzített (0x500000000), az exe ASLR nélkül linkelődik. A mentés csak ugyanahhoz a walker.exe-hez illik (link-időbélyeg ellenőrzés): új build után a régi mentés nem tölthető.
- Ellenőrzés: mentés a 6000. képkockán, külön futásban visszatöltés -> 1000 képkocka múlva a memória bájtra azonos; ugyanabban a futásban visszatöltve is; valódi D3D megjelenítővel is fut.
- Tesztkapcsolók: `WALKER_SAVE_AT=n`, `WALKER_LOAD_AT=n`.
- walker.log: kijelző frissítési frekvencia, és minden 45 ms-nál későbbi képkocka ("late frame") a mikroakadások diagnosztikájához.
- Pálya vége: a gm a nwalker visszatérési d2-jét (1*4) a betöltő d3-ával veti össze -> a betöltő most d1=$80, d3=4-et ad át (különben az Easy-vége / "NOW TRY ARCADE MODE" ágra ment).

## Hang: a játék hangmotorja (gm+$488E.., 2026-11-25)
- 4 csatorna-rekord a gm-ben ($207C28, $207D98, $207F08, $208078; +4 = prioritás, 0 = szabad). Kérés (f_gm_20588E): szabad csatornát keres, különben a legalacsonyabb prioritásút cseréli, ha az <= az újé; különben ELUTASÍTJA az új hangot. Lövés ~9–93, beszéd 1000.
- A hang végét az audio-megszakítás kezeli (gm+$4D4C): minden blokkindításkor a következő blokkot tölti AUDxLC/LEN-be; a lezáró csendblokk ($118A) után a csatornát felszabadítja.
- FIGYELEM tesztekhez: `--mute` és `--wav` nélkül az audio.c nem léptet csatornát -> a megszakítások elmaradnak és a csatornák beragadnak (teszt-műtermék). Hangos teszthez `--wav x.wav` kell.
- walker.log: "sound slot n: priority a -> b" és "audio chN start/stopped" sorok. Ha lövés közben elmarad a hang, a log megmutatja, melyik csatornát tartja foglalva (prioritás) a robbanás.
- Lövés-hang védelem (2026-11-25): a gun-loop (minta $8E7A/$C6EA, prioritás 93) 400-ra emelve a slot-rekordban (main.c log_state), hogy robbanás/becsapódás ne lopja el a csatornáját (az eredeti Amigán is csak 4 csatorna van). `--no-gun-priority` = eredeti viselkedés összehasonlításhoz. Hangpuffer: 80 ms párna az audio.c-ben.

## M6 – beállítások és takarítás (2026-11-25) – kész
- walker.ini: volume, mouse (irányzék-sebesség %), key_fire/lock/up/down/left/right (SDL billentyűnevek). Ctrl+Fel/Le = hangerő (az ini-be is visszaíródik), Ctrl+G = egér elengedése/megfogása (az F11 most teljes képernyő).
- Launcher: hangerő- és egérsebesség-csúszka, 6 billentyű-kiosztás (legördülők), a korábbi kijelző/szűrő/hang/csalás beállítások.
- Takarítás: F10 memóriakép a snap\ mappába az exe mellett (nem a munkakönyvtárba); README.txt a compiled mappában; hangmotor-diagnosztika a walker.log-ban.
- Kontroller (2026-11-25): jobb kar = irányzék, bal kar/d-pad = joystick, A/X/jobb ravasz = tűz, B/bal ravasz/vállgombok = célzás-rázárás, Y = port 2 gomb, Start = Return, Back = Esc; csatlakoztatás/kihúzás közben is működik, kihúzáskor elengedi a gombokat. Ellenőrzés: SDL virtuális kontrollerrel (build/padtest/t2.c). ini: deadzone=0..60.
- Kontroller érzékenység: ini padright (jobb kar sebessége %), padleft (bal kar érzékenysége %), a launcherben két csúszka. Betöltő-képernyő vizsgálat: a menükép ~0,4 s alatt ponttá zsugorodik (4100–4120. kocka), a pont ~3 s-ig áll betöltés közben, a pálya egyszerre jelenik meg (4281–4282.); a gm lemezkezelő kódjában ($51DA..) nincs megjelenítés/animáció. WALKER_SHOT_FROM=n: képernyőmentés csak n. képkockától.
- LOADING animáció (2026-11-25): a gm pontfelhő-animációja (3D pontok, gm+$67A/$7C2/$748 a VBL-ben, $4EA/$56E a copper-IRQ-ban) a betöltő lépései között új alakra (LOADING betűk) morfol; a natív betöltő azonnali volt, így csak 1 pont látszott. native_gm.c load_delay(): a fájlbetöltés 150 KB/s, a kicsomagolás 400 KB/s szimulált idővel fut (rt_poll-lal, hogy a megszakítások léptessék). ini loadtime=% (0 = azonnali), launcher: "Loading animation" jelölőnégyzet. A pályabetöltés kb. +4 s. WALKER_PCS=from:to: képkockánkénti safe point (hibakereséshez).
- LOADING olvashatóság: a pontok ~85 képkocka alatt érnek új alakzatba (3 egység/kocka), ez ugyanannyi, mint egy szimulált betöltési lépés, így a betűk alig álltak. native_gm.c load_delay(): képkockánként 3 extra f_gm_2017C2() hívás (4x morfolási sebesség) -> a LOADING a betöltés alatt nagyrészt kialakult és forog (ellenőrizve képkockákon).

## Screen effects (2026-11-26)
- src/crt.c: scanlines / CRT (aperture grille + glow) / CRT curved (SDL_RenderGeometry grid, vignette by vertex colour).
  Composed at window pixel size in a target texture; scanline profile per output row, aligned to game lines.
  Game pixels have alpha 0 -> additive passes use a custom ONE/ONE blend with colour mod, not SDL's ADD.
- walker.ini effect=0..3, scanlines=0..100 (default 60); Shift+F8 cycles; launcher "Screen effect" + "Scanline darkness".
- Test hook: WALKER_HIDDEN=1 (hidden window), WALKER_WINSHOT=frame:file.bmp (reads back the rendered window).
- curve=0..100 (default 50; 100 = twice the TV-like default) for CRT curved; launcher slider 'Screen curvature', active only with CRT curved.
- Source of the game data: WHDLoad install 'WalkerCrunched' (Codetapper, v1.0 19.06.2002; Walker 1993 DMA/Psygnosis, 3 disks, from Chris Vella's original). Files are the original RNC files; hashes in tools/known_files.txt. ADF->exe pipeline: build_from_adf.sh / tools/prepare.py / tools/adf.py (added 2026-12-05, NOT pushed - user said not to push yet).

## ADF -> exe from the launcher (2026-12-05, not pushed yet)
- Walker.bat -> tools/bootstrap.ps1: asks, downloads WinLibs gcc 16.2.0 (276 MB), SDL2 2.32.10 mingw (14 MB), Python 3.12.10 embeddable (11 MB)
  into toolchain/ (SHA-256 pinned; python hash is first-seen), builds game/Walker Launcher.exe via tools/build.py --launcher-only, starts it.
- Launcher: "Game files" section (top), button -> GetOpenFileName (adf/zip, multi) -> toolchain python tools/build.py --disks ... (hidden, build.log,
  last "[n/m]" line is the progress). Start is disabled until walker.exe + data exist; auto-start only if the game exists. Test hook: --disks a b c.
- build.py needs -D_WIN32_WINNT=0x0A00 with WinLibs (CreateWaitableTimerExW). Never overwrite the running launcher exe during a normal build.
- Launcher window scrolls when taller than the work area. Clean-room test passed: game built with the downloaded toolchain, level frame identical to the MSYS2 build.
- Pitfall found: a trailing backslash before a closing quote in a CreateProcess command line escapes it (strip it from paths).
- Cleanup (2026-12-05): build.py leaves game/cleanup.pending; the launcher, after starting walker.exe and seeing it still running 10 s later,
  deletes toolchain/, build/, gen_all/, raw/, data/ and the __pycache__ dirs next to Walker.bat (only if Walker.bat and tools/build.py exist there).
  Walker.bat with a finished game/ just opens the launcher (delete game/walker.exe to rebuild; the tools are downloaded again).
- Pitfall (2026-12-05): the game needs data/disk1,disk2,disk3 (15-byte markers) or it loops on 'dos: cannot open data/disk3'. prepare.py/build.py now copy them. My earlier clean-room frame compare was invalid (both stuck); re-verified with a real level frame.
