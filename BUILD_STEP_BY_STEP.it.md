# Compilare VPCommunity sul tuo PC, passo per passo

*English: [BUILD_STEP_BY_STEP.md](BUILD_STEP_BY_STEP.md) · Versione tecnica breve: [BUILD.md](BUILD.md)*

Questa guida è per chi **non ha mai compilato un programma**. Trasformerai il codice sorgente di questo repository in
un programma da avviare sul tuo PC. Basta copiare e incollare dei comandi nel terminale.

**Cosa vuol dire «compilare»:** il codice sorgente è testo scritto da persone (C++). Il computer non sa eseguire del
testo: un programma chiamato *compilatore* lo traduce in istruzioni per il processore. Il risultato è una cartella con
il programma `VPinballX_BGFX`, pronto da avviare.

## Prima di iniziare

- **Sistema:** Linux su PC a 64 bit. Abbiamo provato **solo Linux Mint 22.3 / Ubuntu 24.04**. Altre distribuzioni
  probabilmente funzionano, ma con nomi dei pacchetti diversi. Windows, macOS, Raspberry Pi: non sono trattati qui (vedi
  [make/README.md](make/README.md), la guida ufficiale di VPX per tutti i sistemi).
- **Internet:** serve per la prima compilazione (si scaricano da qualche centinaio di MB a qualche GB).
- **Spazio su disco:** tieni liberi almeno 10 GB *(nostra stima, non misurata con precisione)*.
- **Tempo:** la prima volta può servire **da circa 1 ora a diverse ore**, a seconda di internet e del PC. Le volte
  successive è molto più veloce.
- **La tua password:** il passo 1 la chiede una volta, per installare i pacchetti di sistema.

## Passo 1 – Apri il terminale e installa gli strumenti

Apri il **Terminale** (su Mint/Ubuntu: `Ctrl` + `Alt` + `T`). Copia questi due comandi, incollali nel terminale
(`Ctrl` + `Maiusc` + `V`) e premi `Invio`. Scrivi la password quando la chiede (mentre scrivi non compare niente: è
normale) e rispondi `S` o `Y` se chiede conferma.

```bash
sudo apt-get update
```

```bash
sudo apt install git build-essential pkg-config autoconf automake libtool cmake nasm bison curl python3 zlib1g-dev libdrm-dev libgbm-dev libglu1-mesa-dev libegl-dev libgl1-mesa-dev libwayland-dev libwayland-egl-backend-dev libudev-dev libx11-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libxrandr-dev libasound2-dev libpipewire-0.3-dev
```

È lo stesso elenco del VPX ufficiale. Si fa una volta sola.

## Passo 2 – Scarica il codice sorgente

Crea una cartella `vpcommunity` nella tua cartella personale e ci scarica il codice.

```bash
cd ~
git clone -b vpcommunity https://github.com/tm1992v-commits/vpcommunity.git
cd vpcommunity
```

> ⚠️ **Il percorso della cartella non deve contenere spazi** (per esempio `I miei progetti/vpcommunity` non va): uno
> spazio blocca una delle librerie del passo 3. La cartella personale (`~`) va bene.

## Passo 3 – Prepara le librerie esterne (il passo lungo)

VPX usa librerie fatte da altri progetti: finestre e suono (SDL3), grafica (bgfx), immagini (FreeImage), ROM dei
flipper veri (PinMAME), musica e video (FFmpeg) e altre. Questo script scarica le versioni esatte che servono a VPX e le
compila.

```bash
BUILD_TYPE=Release ./platforms/linux-x64/external.sh
```

Scorreranno tantissime righe. **È il passo che richiede più tempo.** Lascia il PC acceso e non farlo andare in
sospensione.

- **Si ferma con un errore di rete, `curl` o `git`?** La connessione si è interrotta. Rilancia lo stesso comando:
  riprende da dove si era fermato.
- **Si ferma dicendo che manca un programma o un file?** Manca un pacchetto del passo 1: rifai il passo 1 e guarda se
  dà errori.

## Passo 4 – Compila VPCommunity

```bash
cmake -DCMAKE_BUILD_TYPE=Release -B build
```

```bash
cmake --build build -- -j"$(nproc)"
```

Il primo comando prepara, il secondo compila (usa tutti i core del processore). Ci vogliono da pochi minuti a circa
mezz'ora. Alla fine, senza righe rosse di errore, il programma è `build/VPinballX_BGFX`.

## Passo 5 – Aggiungi i file di Export 2D

```bash
mkdir -p build/export2d
cp scripts/vpcommunity/profiles/*.ini build/export2d/
cp scripts/vpcommunity/*.sh build/
```

Sono le impostazioni di base del menu Export 2D e tre piccoli script di avvio.

## Passo 6 – Provalo

Tutti i comandi si danno dalla cartella `build`:

```bash
cd build
```

**Gioca il tavolo di esempio di VPX in 3D normale** (è incluso in VPX):

```bash
./VPinballX_BGFX -play assets/exampleTable.vpz
```

**Apri l'editor con il menu Export 2D:**

```bash
./editor.sh assets/exampleTable.vpz
```

Nell'editor: **Export 2D → Screen & Framing...** per scegliere lo schermo, **Save preferences**, poi **Bake all
steps** e **Check & Export 2D**. L'editor scrive una cartella `exampleTable_2d` accanto al tavolo.

**Gioca la versione 2D:**

```bash
./play_2d.sh assets/exampleTable.vpz
```

Tasti principali di VPX: `Maiusc sinistro` / `Maiusc destro` = palette, `Invio` = lancio, `5` = gettone, `1` = via,
`Esc` = menu / uscita.

> Consiglio: per non modificare il tavolo di esempio, copialo prima da un'altra parte (per esempio
> `cp -r assets/exampleTable.vpz ~/`) e usa la copia.

## Più avanti: aggiornare a una versione nuova

Quando il repository riceve modifiche nuove:

```bash
cd ~/vpcommunity
git pull
cmake --build build -- -j"$(nproc)"
cp scripts/vpcommunity/profiles/*.ini build/export2d/
cp scripts/vpcommunity/*.sh build/
```

Il passo 3 va rifatto solo se cambiano le librerie; se dopo un aggiornamento la compilazione fallisce, rifai il passo 3.

## Qualcosa non va?

- Copia le **ultime 20-30 righe** del terminale e apri una Issue o una Discussion su questo repository: scrivi quale
  passo, quale Linux e quale PC.
- Non pubblicare percorsi o dati personali che non vuoi condividere (il terminale può mostrare il tuo nome utente).
