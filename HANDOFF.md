# Walker (Amiga) asset-kinyerés — átadás Claude Code-nak

> Projekt: a DMA Design / Psygnosis **Walker** (1993, Amiga OCS) WHDLoad-telepítéséből
> sprite-ok, hátterek, zene, hangok kinyerése PNG/WAV formátumba.
> Forrás a felhasználó gépén: `C:\ai\Walker_Amiga\WalkerCrunched\data\`
> Eddigi kimenet: `C:\ai\Walker_Amiga\extracted\` (lásd 11. pont).
> A `tools/` mappában lévő minden szkript tesztelve van (eredmények reprodukálva).

---

## 0. TL;DR — hol tartunk

| Terület | Állapot |
|---|---|
| RNC kicsomagolás (titkosított!) | ✅ kész, mind a 25 fájl + 8 beágyazott blokk |
| Teljes képernyők (cím, logók, game over) | ✅ pixelpontos |
| Végefilmek (IFF ANIM) | ✅ 153 kocka + GIF |
| Hangok | ✅ 198 WAV (4 bites minták) · ⚠️ 8 bites effektek még nincsenek kinyerve |
| BOB sprite-ok (ellenfelek, járművek, emberek, robbanások) | ✅ 101 bank / 957 kocka, valódi paletta, pixelpontos igazítás |
| **A játékos Walker mechje + a kék forgó ellenfél** | ❌ **csak 1 bites sziluett van meg**, a színes bitsíkok nem találhatók |
| Háttércsempék / pályatérkép | ❌ nincs megfejtve |
| Paletta indexsorrend | ⚠️ az értékek biztosak, a sorrend becslés |

**A fő nyitott feladat: megtalálni a mech színes grafikáját** (8. pont).

---

## 1. Fájlok és szerepük

`data/` mappa: `boot`, `Walker` (loader, 68k kód), `disk1-3` (szöveges jelzők), és 25 db `*.pp?`:

| kiterjesztés | jelentés | példák |
|---|---|---|
| `.ppp` | public RAM: kód vagy adat | `nwalker.ppp` = játékmotor (68k kód), `nwlevN.ppp` = pályaadat |
| `.ppd` | public RAM: adat | `nwalker.ppd` = 377 KB, főleg 1 bites sziluettek |
| `.ppc` | **chip RAM**: grafika + hang (blitter csak ezt éri el) | `nwlevN.ppc` ≈ 330 KB, `nwalker.ppc` 76 KB |

A `gmanager.ppd` tartalmazza a játék **belső fájltábláját** (34 bejegyzés). Ebből **11 hiányzik** a telepítésből:
`game/platform.ppp/.ppd/.ppc`, `plev1..4/plev1..4.ppp/.ppc`. (Ugyanitt van a stáblista is.)

Kicsomagolt méretek (bájt): ends.ppc 409126 · ends.ppd 299058 · ends.ppp 3384 · frontend.ppc 461654 · frontend.ppd 378220 · frontend.ppp 13054 · gameover.ppc 152896 · gameover.ppd 168 · gameover.ppp 978 · gmanager.ppc 22074 · gmanager.ppd 3542 · gmanager.ppp 25618 · logo.ppc 230526 · nwalker.ppc 76294 · nwalker.ppd 377704 · nwalker.ppp 23736 · nwlev1.ppc 334922 · nwlev1.ppp 82600 · nwlev2.ppc 332488 · nwlev2.ppp 92334 · nwlev3.ppc 335824 · nwlev3.ppp 84198 · nwlev4.ppc 320648 · nwlev4.ppp 93360 · speech.ppp 268470

---

## 2. RNC ProPack 1 — titkosítással

Minden `.pp?` fájl: `"RNC" 01` fejléc (18 bájt: magic, method, unpacked size BE32, packed size BE32, unpacked CRC16, packed CRC16, leeway, chunks).

- A bitfolyam első 2 bitje flag: bit0 = "packed", **bit1 = "encrypted"** — Walkernél mindenhol be van állítva.
- Titkosítás: **16 bites kulcs**, csak a literál bájtokat érinti: `out = (key ^ byte) & 0xFF`, minden literál-blokk után `ror.w #1, key`.
- **A kulcs fájlonként más**, sehol nincs tárolva.
- Kulcs-visszafejtés (gyors, egzakt): a kimenet = `alap XOR maszk(kulcs)`, és a maszk lineáris a kulcs bitjeiben; a RNC CRC-16 is lineáris. 17 dekódolás (kulcs=0 és a 16 egybites kulcs) → 65536 lépéses keresés a fejléc CRC-jére. Kis fájloknál több ekvivalens kulcs adódhat (azonos kimenet). Ha nem ekvivalensek, a helyes az, amelyiknél a kimenet entrópiája a legkisebb / legtöbb a nulla bájt.
- Kulcsok: `tools/rnc_keys.txt` (pl. `gmanager.ppp 2686`, `speech.ppp 2382`, `nwlev1.ppc 000b`).
- **Beágyazott RNC blokkok** a kicsomagolt `nwlevN.ppp`-kben (mind kulcs **0x0016**):
  - nwlev1: 0xD714 (→38400 B), 0x13DC6 (→17024 B)
  - nwlev2: 0xF9FC, 0x163CC · nwlev3: 0xEE08, 0x14404 · nwlev4: 0xE1B2, 0x167CE
  - A 38400 B-os blokk eleje ugyanaz a körkörös maszk-minta, mint `nwlev1.ppc` 0xC94-nél; **tartalma még nincs értelmezve** (nem 320×192×5 kép). A 17024 B-os mind a 4 pályán azonos.
  - `gmanager.ppp` 0x620E-nél álpozitív "RNC" találat (értelmetlen fejléc).

Eszköz: `tools/build_rnc_tools.py` → `rnc_solve`, `rnc_unp` (Lab313 `rnc_propack_source` alapján, 499e8128 commit; foltozva: titkosítási flag elnyelése kulcs nélkül is, 0x400000-es pufferek). Lásd 10. pont.

---

## 3. Memória / képernyő

- Chip-blokkok **betöltési báziscíme 0x7000**: copperlistában lévő abszolút cím − 0x7000 = fájlon belüli offset (logo.ppc, gameover.ppc igazolta).
- Játékképernyő (`nwlevN.ppc` copperlista @0x7C, vége @0xC90, 773 utasítás): `BPLCON0=0x6600` → **6 bitsík, dual playfield** (PF1 = 1,3,5 sík → színek 0–7; PF2 = 2,4,6 → 8–15). DIWSTRT 0x22A1 / DIWSTOP 0xE2C1, DDF 0x38–0xD0, BPL1MOD=0, BPL2MOD=2.
- A blitter-rutinok szerint a háttérpuffer **336×192, 42 bájt/sor, bitsík-lépésköz 0x1F80 (8064)**. A copperlista bitplane-mutatói (0x6C400…) futásidejű pufferek, nem fájladat.
- A copperlista soronként írja a COLOR07 és COLOR17–31 regisztereket (sprite-színek!), a fájlban mind 0 — **a palettát futásidőben tölti a játék**, táblát még nem találtunk.
- A copper COLOR-írást kereső 68k-mintakeresés (`$180(a6)` stb.) nem talált paletta-betöltőt.

---

## 4. Teljes képernyők (✅)

Copperlista-elemzéssel (`tools/copper.py`), pixelpontos:

| kép | forrás | formátum | fájl-offset (cím − 0x7000) |
|---|---|---|---|
| WALKER cím | logo.ppc, copper @0x1DAA | 320×256 HAM6 | 0x1083E |
| DMA Design | logo.ppc, copper @0x1CCA | 320×256 HAM6 | 0x1F83E |
| Psygnosis presents | logo.ppc, copper @0x1BB2 | 320×200, 5 sík | 0x2E83E |
| Game Over | gameover.ppc | 320×192, 5 sík, síkméret 7680 | 0x0 (2. másolat 0x9600) — paletta: `gameover.ppd` első 32 szava |

`frontend.ppc` copperlistái (0xE078, 0xE24C HAM6, 0xE340, 0xE4DC) futásidejű pufferre mutatnak → a menügrafika máshol / csempékből áll; **nincs kinyerve**.

## 5. Végefilmek (✅)

`ends.ppc` @0: IFF FORM ANIM, 102 kocka; `ends.ppd` @0x104: FORM ANIM, 51 kocka. 320×256, 32 szín, DPaint ANIM op5. Dekóder: `tools/iff.py`.

## 6. Hangok (részben)

- Minták: **8 bites előjeles PCM, 4 bitre kvantálva** (alsó nibble 0) → detektor: blokkok, ahol a bájtok >75%-ának alsó nibble-je 0.
- `speech.ppp`: 0x0–0x8A00 68k kód (lejátszó táblákkal), utána minták. A kódban ismétlődő minta: `D1FC xxxxxxxx` (adda.l #offset,a0) · `303C xxxx` (move.w #len,d0) · `323C xxxx` (move.w #vol,d1, 0–64). 40 egyedi offset = mondatkezdetek; `0x4184C`, vol=0 = csend/szünet buffer.
- Mintavételi frekvencia **nem ismert**, 11025 Hz-cel exportálva.
- ⚠️ **Hiányzik:** `nwalker.ppc` 0x0–0x10000 és `nwlevN.ppc` ~0x4AA00– környéke **teljes 8 bites PCM** (hullámalak alapján egyértelmű), a 4 bites detektor kihagyta. Zene (modul) nincs a lemezen.

---

## 7. BOB sprite-ok (✅ — a fő eredmény)

### Formátum (a játékkódból visszafejtve, `nwalker.ppp`)

| cím | rutin | BLTCON0 | jelentés |
|---|---|---|---|
| 0x320A | blit_erase | `shift \| 0x0B0A` | A=maszk, C/D=képernyő, minterm 0x0A (lyukasztás) |
| 0x331C | blit_bob | `shift \| 0x0FCA` | A=maszk, B=sík, C/D=képernyő, minterm 0xCA (cookie-cut) |
| BLTSIZE @0x352E (rutin 0x343A után) | blit_or | `shift \| 0x0BFA` | A=sík, C/D, minterm 0xFA (**maszk nélküli OR-blit** → léteznek csak-sík bankok!) |

Regiszterek: `a0`=adat, `a1`=egy sík mérete bájtban, `d0`=síkok száma, `d1`=x (>>4 szóoszlop, &15 shift), `d2`=y (0–191), `d3`=szélesség szavakban−1, `d4`=magasság. Maszk címe = `a0 + d0*a1`. Képernyő-sík léptetés: `adda.w #$1F80`.

**Tárolás: `[sík0][sík1]…[sík n−1][MASZK]`**, mind azonos méretű (`szó×2×magasság`), fejléc nélkül, kockák egymás után.

### Detektor (`tools/walker_bobs.py`)
1. Minden S síkméretre és n síkszámra: ahol `(sík0|…|sík n−1) & ~maszk == 0` és a maszk lefedettsége 30–98,5% → jelölt; ≥3 egymást követő kocka = bank.
2. Geometria: `2·w·h = S` faktorizációk közül a maszk vízszintes+függőleges összefüggősége alapján.
3. Igazítás: ±sorszélességnyi eltolás, amelynél a maszk legkevésbé éri a doboz széleit (ez javította az „átcsúszó” sprite-okat).
4. Hangrégiók kizárva.

Eredmény: nwlev1 22/220 · nwlev2 19/244 · nwlev3 26/219 · nwlev4 26/233 · nwalker.ppc 2/10 (HUD-feliratok: „GUN TEMP”, „SHIELD LOW”, „LOCK ON/OFF”) · frontend.ppc 6/31 → **101 bank, 957 kocka**. Majdnem mind **n=3**.
Tartalom: futó gyalogosok (16×13), tankok, önjáró löveg (64×54), helikopter forgó rotorral (64×48), buszok, mozdony, rakéták (32×125), összedőlő épületek, robbanások, konténerek, „MIDDLE EAST” felirat.
A pályafájlok eleje (~0xBC00–0xEC00) mind a 4 pályán azonos (közös sprite-ok).

### Paletta
A felhasználó két referencia sprite-lapjából (mech + kék ellenfél) **16 pontos Amiga-szín**:
- szürke készlet: `000 222 333 444 556 777 999 FFF`
- kék készlet: `000 11B 228 456 25E 47F F00 FF0`

A 3 síkos BOB-ok jelenleg a szürke készlettel renderelve, **indexelt PNG** (0 = átlátszó, 1–7 szürke, 8–14 kék, 15 = „0-s szín a maszkon belül” → fekete). **Az indexek sorrendje csak becslés** (növekvő rámpa); melyik bank melyik készletet használja, nem tudjuk.

---

## 8. ❗ A játékos mechje és a kék forgó ellenfél — NYITOTT

A felhasználó referencia-lapjai (64×64-es cellák: mech állás + 16 lépés + halál/robbanás; 40×40-es cellák: 9×9 = ~81 kocka forgó kék gép) **bitre pontosan** egyeznek a játék adataival — de csak a sziluett.

**Megtalálva (sziluett, 1 bit/pixel):**
- mech: `nwalker.ppd` 0x40C65 (0x40C64 bit-eltolva), 8 bájt/sor, 63 sor, **lépésköz 504** (0x40E5D a következő kocka)
- kék gép: `nwalker.ppd` 0x48671, 6 bájt/sor (xoff=1), kockánként ~204 bájt, változó méret → valószínűleg leírótábla is van

**Kimerítően NEM találtuk a színes bitsíkokat** (mind a 25 kicsomagolt fájl + embedded blokkok):
- részhalmaz-keresés a sziluettre: minden offset, **mind a 8 bit-eltolás**, sorszélesség 8/9/10 bájt → csak maga a sziluett
- színkonzisztencia-keresés (minden színrégió vagy teljesen be, vagy ki)
- sor-interleave (stride 2–6× sorszélesség), chunky 4bpp (24/20/28/32 bájt/sor), hardversprite-elrendezés (2 szó/sor, 16 px oszlopok)
- n=5,6,7 síkos BOB-scan
- maszk-elöl elrendezés
- `nwalker.ppd` mellett/előtt lévő blokkok (a szomszédos 504 B-os blokkok a **következő kockák** sziluettjei, nem síkok)

**`nwalker.ppd` szerkezete:**
- 0x0000–0x0400: tábla; 0x30-tól **BE32 abszolút chip-címek** ~0x18A64–0x18F9C körül (pl. `0x00018E8C`, `0x00018A64`)
- 0x0400: szinusz-/koszinusztábla (16 bites)
- 0x2000: nullák
- **0x6000: kicsomagolt (unrolled) másoló kód**: `43F9 0001 8E8C` (`lea $18E8C,a1`) + több száz `22D8` (`move.l (a0)+,(a1)+`)
- 0x8000–végéig (≈370 KB): 1 bites sziluettek (~749 db 504 B-os blokknyi)

**Hipotézisek (valószínűség szerint):**
1. **A grafika futásidőben áll elő / másolódik a chip-be** — erre utal a 0x6000-es unrolled `move.l` másoló és a 0x30-as chip-cím tábla (0x18xxx). Követni kell: ki hívja, honnan másol (a0), és hogy a forrás nem egy eddig értelmezetlen (pl. tömörített) régió-e.
2. **A hiányzó 11 fájl** (`platform.*`, `plev1–4.*`) tartalmaz grafikát, amit ez a telepítés nem tartalmaz.
3. **Értelmezetlen magas entrópiájú régiók**: `nwlev1.ppc` ~0x1000–0xBC00 (copperlista vége után, pályánként eltérő), a 38400 B-os beágyazott blokkok, `nwalker.ppd` 0x0–0x8000.
4. Saját tömörítés/kódolás (nem RNC) a sziluett + sík adatokra.

**Javasolt következő lépések:**
1. Disassemblálni `nwalker.ppp`-t (capstone, `CS_MODE_M68K_000`) és megkeresni: a három blit-rutin **hívóit** (lehet, hogy jump-táblán át — a lineáris disasm nem találta a `bsr`-eket), a `nwalker.ppd` 0x6000-es másoló hívóját, és a 0x30-as címtábla használatát. Figyelem: a modulok pozíció-független kódot használnak (`lea (d8,pc,xn)`, `movea.l (0,a0),a0`), és jump-táblán keresztül hívnak (`4E92` = `jsr (a2)`).
2. A `speech.ppp` és a pálya-`.ppp` kódja is hív motorrutinokat — ott is keresni a mech-rajzolást.
3. **Ground truth**: ha lehetséges, emulátorban (WinUAE/FS-UAE + Kickstart + WHDLoad) futtatni, és játék közben chip-RAM dumpot készíteni; a dumpban a `tools/find_reference.py`-vel azonnal megtalálható a mech, és visszakövethető, honnan került oda.
4. Megkérdezni a felhasználót, honnan vannak a referencia-lapok (más kiadás? emulátor-rip?).

---

## 9. Egyéb nyitott feladatok

- Háttércsempék/pályatérkép (`nwlevN.ppp` indextáblák 0x7EE-től: 16 bites, lépcsőzetesen növekvő értékek → csempe-index térkép); a csempegrafika maszk nélküli, a BOB-detektor nem látja.
- `frontend.ppc/.ppd` menügrafika és a `frontend.ppd` eleji szövegek (`"F1   Easy\rF3..."`).
- 8 bites PCM effektek kinyerése (6. pont) + helyes mintavételi frekvencia (Paula period a lejátszóból).
- Paletta-tábla megtalálása (a fade-rutin tölti a copperlistát) → indexsorrend igazolása.

---

## 10. Eszközök (`tools/`) — mind tesztelve

```bash
# 1) RNC eszközök építése
git clone --depth 1 https://github.com/lab313ru/rnc_propack_source.git rnc_src
python3 tools/build_rnc_tools.py rnc_src          # -> ./rnc_solve, ./rnc_unp

# 2) kulcs + kicsomagolás
./rnc_solve data/nwlev1.ppc                        # -> 000b (+ esetleg ekvivalensek)
./rnc_unp   data/nwlev1.ppc 000b nwlev1.ppc.bin    # stderr: crc ... OK

# 3) sprite-ok (Pillow + numpy kell)
python3 -I tools/walker_bobs.py raw/nwlev1.ppc.bin raw/nwlev2.ppc.bin --out sprites/
#    nwlev1 -> 22 bank / 220 kocka (ellenőrzött)

# 4) referencia-sprite keresése
python3 -I tools/find_reference.py ref_mech.png 0 0 64 64 --data raw/ --mask
python3 -I tools/find_reference.py ref_mech.png 0 0 64 64 --data raw/ --planes-rb 8
```

- `copper.py` — copperlista-elemző (BPLCON0, DIW/DDF, színek, bitplane-mutatók; `find_copperlists`)
- `iff.py` — IFF ILBM/ANIM dekóder (ByteRun1, op5 delta, HAM/EHB)
- `planar.py` — planar → kép (szekvenciális / sorinterleave)
- `walker_bobs.py` — BOB-detektor + exportáló (palettával, igazítással)
- `find_reference.py` — referencia-kép sziluettjének + síkjainak keresése
- `rnc_keys.txt` — fájl → kulcs

Python-szkripteket a kicsomagolt (nem megbízható) adatokon `python3 -I`-vel érdemes futtatni.

---

## 11. Már legyártott kimenetek (`C:\ai\Walker_Amiga\extracted\`)

- `screens/` (5 PNG), `anims/` (153 PNG + 2 GIF), `audio/` (198 WAV + `_manifest.txt`)
- `raw/` — a 25 kicsomagolt `.bin`
- `sprite_sheets/` — **elavult** (első kör, rossz formátum-feltevés)
- `sprites_v2.zip` — **elavult** (helyes formátum, szürke rámpa, igazítás nélkül)
- **`sprites_v3.zip`** — aktuális: 101 bank / 957 kocka, valódi paletta, igazítva, indexelt PNG + GIF + kontaktlap; benne a 8 beágyazott blokk `.bin`-je is
- `OLVASSEL.md`, `ALLAPOT_sprite.md`, `ALLAPOT_sprite_v3.md` — korábbi állapotjelentések (magyar)
- A felhasználó referencia-lapjai **nincsenek** a mappában — kérd el őket (mech: 1152×192, 64×64-es cellák; kék gép: 360×360, 40×40-es cellák).
