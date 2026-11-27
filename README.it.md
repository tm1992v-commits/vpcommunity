# VPCommunity (italiano)

**Un fork indipendente di [Visual Pinball X](https://github.com/vpinball/vpinball) che aggiunge l'esportazione
«cotta» in 2D dei tavoli e un giocatore 2D leggero, per far girare i tavoli VPX su hardware economico.**

> VPCommunity **non** è un progetto ufficiale di Visual Pinball e non è affiliato né approvato dal team di sviluppo
> di Visual Pinball. Il merito di Visual Pinball X va a Randy Davis e al Visual Pinball development team.
> Il documento di riferimento è il [README in inglese](README.md).

## Perché esiste
Amiamo il virtual pinball e crediamo che ci siano ancora tante possibilità da esplorare. Un tavolo moderno in 3D
completo, su un telefono economico, va a circa **4,5 FPS**. Abbiamo provato a «cuocere» il tavolo una volta sul PC
(fondo, luci, palette, pezzi mobili trasformati in immagini) lasciando a VPX la fisica e lo script veri. Sullo stesso
telefono il tavolo va a circa **60 FPS**.

Il lavoro è stato fatto in pochi giorni da una persona sola, **con l'aiuto dell'intelligenza artificiale (Claude, di
Anthropic)**. Alcune cose funzionano, altre sono a metà, altre sono solo idee. Da soli è difficile fare tutto: per
questo lo pubblichiamo e **cerchiamo persone che vogliano contribuire, anche con una piccola parte**. Il progetto non è
abbandonato: ha bisogno di una comunità per crescere.

## Cosa c'è (stato reale)
- **Export 2D** e **Play2D**: funzionano sui nostri tavoli di prova su un PC Linux (Linux Mint 22.3, x86_64);
  60 FPS misurati su un Redmi Note 11 con una versione precedente.
- **Menu Export 2D** e pannello **Screen & Framing** nell'editor LiveEdit: funzionano sul PC, in parte provati a mano.
- **Raspberry Pi**: script scritto, **mai provato** (il Raspberry non c'era).
- Il supporto Linux **non** è nostro: VPX ufficiale gira già su Linux.

Dettagli: [ROADMAP.md](ROADMAP.md) · compilazione: [BUILD.md](BUILD.md) · struttura: [ARCHITECTURE.md](ARCHITECTURE.md)
· come contribuire: [CONTRIBUTING.md](CONTRIBUTING.md).

## Licenza
VPX non è tutto GPL (vedi [LICENSE](LICENSE)): i file senza la riga `// license:GPLv3+` hanno ancora la vecchia
licenza, che **vieta l'uso commerciale**. Le nostre modifiche sono tutte **GPL-3.0-or-later**. Le build di questo fork,
come quelle di VPX ufficiale, **non si possono vendere**. Nessun tavolo è incluso.

## Contatti
Issue e Discussions su questo repository · email **themeloohgames@gmail.com**
