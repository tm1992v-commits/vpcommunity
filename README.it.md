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

### Chi c'è dietro, e perché pubblichiamo una versione pronta
Dietro VPCommunity c'è un appassionato di flipper e creator indipendente, non uno sviluppatore C++ di professione.
L'idea è **unire l'intelligenza artificiale alla conoscenza vera dei flipper e di ciò che serve alla community**, per
fare strumenti gratuiti e utili. Gran parte del codice l'ha scritta l'AI; le idee, le scelte, le prove su tavoli e
dispositivi veri e la responsabilità di ciò che si pubblica sono di una persona. Lo diciamo apertamente perché è giusto.

**Un'opinione personale sull'AI.** Molte persone nella community sono contrarie all'uso dell'AI, e lo rispetto. Io la
penso diversamente e voglio che si veda: usare l'AI per **colmare ciò che manca e migliorare ciò che c'è già** è una
cosa positiva, se lo si fa apertamente, conoscendo l'argomento e prendendosi la responsabilità del risultato. Non so
come la pensino gli altri, e sono contento di parlarne. *— TheMelooh*

Per questo nelle [Releases](../../releases) c'è una **versione Linux x86_64 pronta da usare, compilata da noi**. VPX
ufficiale pubblica già le sue versioni per Linux, ma gli strumenti Export 2D / Play2D e le modifiche a LiveEdit di
questo fork esistevano solo come codice sorgente. Compilare VPX richiede ore e molte librerie, e la maggior parte dei
giocatori e degli autori di tavoli non lo farà mai: con la versione pronta chiunque può provare l'export 2D in pochi
minuti e dirci cosa non va.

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
