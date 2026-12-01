# geometron

Tool per l'elaborazione geometrica di dati spaziali, basato sulla libreria
[GEOS](https://libgeos.org). Si usa da riga di comando (`geometron.exe`) oppure da una
semplice interfaccia a finestra unica (`geometron_gui.exe`).

Ogni funzionalità è un **comando** che di norma carica uno o più layer (shapefile o tabelle di
una file geodatabase Esri), esegue un'elaborazione geometrica e salva il risultato.

* C++17, progetto **Visual Studio 2022** (`geometron.sln`, x64). C'è anche un `CMakeLists.txt` per Linux/macOS/CI.
* **GEOS solo tramite API C** (`geos_c.h`, funzioni rientranti `*_r` con `GEOSContextHandle_t`).
  L'API C++ di GEOS non viene mai usata. Il simbolo `GEOS_USE_ONLY_R_API` è definito in tutta la
  soluzione, quindi le funzioni non rientranti non sono nemmeno dichiarate.
* Lettura/scrittura shapefile (`.shp`, `.shx`, `.dbf`, più `.prj`/`.cpg`) con una libreria propria,
  senza dipendenze esterne.
* Lettura/scrittura **file geodatabase** (`.gdb`) con la [Esri File Geodatabase API](https://github.com/Esri/file-geodatabase-api)
  (opzionale, vedi sotto).
* Parallelismo con **OpenMP** dove ha senso. Ogni thread ha il proprio contesto GEOS.

## Struttura

```
geometron.sln              soluzione Visual Studio 2022
vcpkg.json                 dipendenze (GEOS) per vcpkg in modalità manifest
vs/                        progetti: geometron_lib (lib statica), geometron (exe console),
                           geometron_gui (exe Windows), geometron_tests (exe)
src/core/                  contesto GEOS, architettura comandi (parametri descritti, RunContext)
src/io/                    attribute_table (attributi generici), shp_file (shp/shx), dbf_file (dbf),
                           shapefile_layer (conversione <-> GEOS), filegdb_layer (FileGDB),
                           datasource (scelta del formato dal percorso)
src/algo/                  algoritmi geometrici (line_snapper: snap del bordo dei poligoni su linee;
                           river_flow: bacini di Voronoi e flusso su un grafo di fiumi)
src/commands/              comandi del tool (info, snap, flow), registro dei comandi, RunContext console
src/app/main.cpp           entry point console
src/gui/main_gui.cpp       interfaccia grafica Win32
tests/test_main.cpp        test automatici e generatore dei dati di esempio
data/sample/               dati di esempio (particelle + linee di confine)
```

## Compilazione con Visual Studio 2022

Servono il workload *Sviluppo di applicazioni desktop con C++* e GEOS ≥ 3.11 (vengono usate
`GEOSCoordSeq_copyFromBuffer_r` e `GEOSGeom_createRectangle_r`).

### GEOS in `z:\libs\GEOS` (default)

Nei progetti, sia in Debug sia in Release, sono già impostati:

| impostazione | valore |
|---|---|
| C/C++ › Generale › Directory di inclusione aggiuntive | `z:\libs\GEOS\include` |
| Linker › Generale › Directory librerie aggiuntive | `z:\libs\GEOS\lib` |
| Linker › Input › Dipendenze aggiuntive | `geos_c.lib` |

Basta aprire `geometron.sln`, scegliere `Release | x64` e compilare. Gli eseguibili finiscono in
`bin\x64\<Configurazione>\`. A runtime serve `geos_c.dll` (e `geos.dll`): se esiste
`z:\libs\GEOS\bin`, le DLL vengono copiate accanto all'eseguibile dopo la build, altrimenti
devono essere nel `PATH`.

### File geodatabase (Esri File Geodatabase API, opzionale)

Per leggere e scrivere `.gdb` serve la **Esri File Geodatabase API 1.5.x** (gratuita, licenza
Apache 2.0): <https://github.com/Esri/file-geodatabase-api>. Si scarica la build per
Visual Studio 2022 e la si estrae in `z:\libs\FileGDB_API`, in modo da avere:

```
z:\libs\FileGDB_API\include\FileGDBAPI.h
z:\libs\FileGDB_API\lib64\FileGDBAPI.lib   FileGDBAPID.lib
z:\libs\FileGDB_API\bin64\FileGDBAPI.dll   FileGDBAPID.dll
```

Se `include\FileGDBAPI.h` esiste, `vs/common.props` attiva da solo il supporto: definisce
`GEOMETRON_WITH_FILEGDB`, aggiunge include e librerie (`FileGDBAPID.lib` in Debug,
`FileGDBAPI.lib` in Release) e copia la DLL accanto agli eseguibili. Un'altra cartella si
indica con `/p:FileGdbRoot=...`; `/p:GeometronWithFileGdb=false` lo disattiva. Senza la
libreria tutto funziona lo stesso, ma i percorsi `.gdb` danno un errore esplicito
(`geometron version` dice se il supporto è presente).

Perché la libreria Esri e non "OpenFileGDB": OpenFileGDB è il driver di GDAL e non esiste
come libreria separata, quindi usarlo vorrebbe dire dipendere da tutto GDAL (e dalle sue
dipendenze). La FileGDB API è una sola DLL, legge e scrive, ed è quella usata da Esri.

### In alternativa: vcpkg

`vcpkg.json` dichiara la dipendenza `geos`. Dopo `vcpkg integrate install` (una volta sola) si
compila con:

```
msbuild geometron.sln /p:Configuration=Release /p:Platform=x64 /p:GeometronUseVcpkg=true
```

Visual Studio scarica e compila GEOS in `vcpkg_installed/` e copia le DLL accanto all'eseguibile.
Le impostazioni comuni (C++17, OpenMP, `/utf-8`, vcpkg) sono in `vs/common.props`.

### Linux / macOS (CMake)

```
sudo apt install libgeos-dev cmake g++     # Debian/Ubuntu
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/geometron_tests
```

Con la FileGDB API per Linux: `-DGEOMETRON_WITH_FILEGDB=ON -DFILEGDB_ROOT=/percorso/FileGDB_API`
(a runtime la cartella `lib` della API va nel `LD_LIBRARY_PATH`).

## Interfaccia grafica

`geometron_gui.exe` è una finestra unica, senza parti cartografiche:

* **Operazione**: menu con i comandi disponibili e la loro descrizione;
* **Parametri**: i controlli sono generati dalla descrizione dei parametri del comando
  (layer in ingresso e in uscita con il pulsante `...` per scegliere uno shapefile o una tabella
  di una `.gdb`, caselle per i numeri, menu per le scelte, caselle di spunta per i sì/no);
  passando il mouse su un controllo compare la spiegazione;
* **opzioni**: numero di thread, messaggi dettagliati, sovrascrittura dell'uscita (se non è
  spuntata e l'uscita esiste, viene chiesta conferma);
* **Esegui** / **Interrompi**, barra di avanzamento con la fase corrente e registro dei messaggi.

L'elaborazione gira in un thread separato, quindi la finestra resta utilizzabile; i valori
inseriti restano memorizzati cambiando operazione. Un nuovo comando compare nell'interfaccia
senza scrivere codice di interfaccia (vedi *Aggiungere un comando*).

## Uso

```
geometron [opzioni globali] <comando> [parametri]

comandi:
  info       mostra informazioni su un layer (shapefile o FileGDB)
  snap       aggancia il bordo dei poligoni ai vertici di linee vicine
  flow       bacini locali (Voronoi) e flusso accumulato di un grafo di fiumi
  help       help generale o di un comando (geometron help snap)
  version    versione di geometron e di GEOS

opzioni globali (in qualunque posizione):
  -j, --threads N   numero di thread OpenMP (default: tutti i core)
  -v, --verbose     output dettagliato e avanzamento delle fasi (lettura, snap, scrittura)
  -q, --quiet       nessun output se non gli errori
  -y, --overwrite   sovrascrive il layer di uscita se esiste già (altrimenti è un errore)
```

Un **layer** è un file `.shp` oppure una tabella dentro una file geodatabase: si scrive il
percorso della `.gdb` seguito dal nome della tabella, eventualmente dentro un feature dataset:

```
C:\dati\particelle.shp
C:\dati\catasto.gdb\particelle
C:\dati\catasto.gdb\rilievo\particelle       (feature dataset "rilievo")
```

In scrittura la `.gdb` viene creata se non esiste. Sistema di riferimento e griglia di
coordinate (risoluzione/tolleranza) di una tabella letta da una `.gdb` vengono conservati; per
dati provenienti da shapefile si usa la risoluzione 0,0001 (1e-9 per coordinate geografiche).
Gli attributi passano da un formato all'altro: interi, reali, testi (UTF-8), date e booleani.

### `snap`

```
geometron snap --lines confini.shp --polygons particelle.shp --tolerance 0.5 --output particelle_snap.shp
```

| opzione | descrizione |
|---|---|
| `-l, --lines LAYER` | layer lineare di riferimento |
| `-p, --polygons LAYER` | layer poligonale da modificare |
| `-t, --tolerance DIST` | distanza massima di ricerca, nelle unità del layer (si accetta anche la virgola) |
| `-o, --output LAYER` | layer di uscita con gli attributi dei poligoni (e il loro sistema di riferimento) |
| `--on-invalid keep\|revert\|fix` | cosa fare se un poligono risulta non valido dopo lo snap: `keep` lo tiene (default) e lo segnala, `revert` rimette la geometria originale, `fix` applica `GEOSMakeValid` |

Il comando cerca, per ogni poligono, i tratti di bordo che distano meno della tolleranza da una
linea e li **sostituisce con la sequenza di vertici della linea**. Dopo l'operazione il bordo
coincide esattamente con la linea e i suoi vertici in quel tratto sono, bit a bit, quelli della
linea. Non è uno snap "vertice sul vertice più vicino": il numero di vertici del tratto può
cambiare. Due poligoni adiacenti agganciati alla stessa linea condividono quindi esattamente
gli stessi vertici sul confine, senza buchi né sovrapposizioni.

Esempio con i dati inclusi:

```
geometron snap -l data/sample/boundaries.shp -p data/sample/parcels.shp -t 1 -o parcels_snapped.shp
geometron info --check-valid parcels_snapped.shp

geometron snap -l data/sample/boundaries.shp -p data/sample/parcels.shp -t 1 -o risultati.gdb/parcels_snapped
```

`data/sample/parcels.shp` contiene una griglia 3×2 di particelle i cui confini interni sono stati
"digitalizzati" in modo leggermente diverso da una particella all'altra. `boundaries.shp` contiene
i confini corretti. Dopo lo snap le particelle formano una copertura perfetta (l'unione è un solo
poligono di area 300×200).

Con `-v` il comando mostra l'avanzamento di ogni fase (una riga aggiornata ogni secondo sulla
console, ogni 10 secondi se l'output è rediretto su file) con il tempo stimato rimanente:

```
[lettura linee] 298/298 (100.0%) 0.0 s
[lettura poligoni] 22500/22500 (100.0%) 0.1 s
[indice linee] 298 linee, 2235298 vertici, 0.05 s
[snap] 12034/22500 (53.5%) 0.8 s, circa 1 s rimanenti
```

#### Come funziona

Per ogni anello (esterno o buco):

1. si cercano i pezzi di linea vicini con un indice spaziale. Le linee sono divise in pezzi di
   32 segmenti, quindi una linea lunga che attraversa tutto il dataset viene esaminata solo
   vicino al poligono;
2. si marcano i vertici della linea entro tolleranza dall'anello e si controlla, campionandoli,
   che anche i segmenti tra loro restino entro tolleranza. Le distanze si calcolano con un indice
   dei segmenti dell'anello, in O(log n) per query;
3. ogni sequenza massimale di vertici e segmenti vicini (*run*) è un tratto da applicare.
   Alle estremità si tolgono i vertici che "sforano" oltre un angolo del poligono (linea che
   prosegue verso il poligono vicino);
4. gli estremi del run vengono proiettati sull'anello e individuano due archi possibili. Si sceglie
   quello i cui vertici sono tutti entro tolleranza dal run e la cui lunghezza è più vicina a quella del run;
5. i vertici dell'arco vengono sostituiti dai vertici del run, nel verso dell'anello. I vertici
   adiacenti agli estremi ed entro tolleranza vengono assorbiti, per non lasciare "dentini";
6. i vertici inseriti sono *bloccati*: un'altra linea non può rimuoverli, quindi più linee consecutive
   lungo lo stesso bordo vengono applicate tutte. Fanno eccezione i vertici vicini al nodo in cui
   le due linee si incontrano;
7. una linea chiusa che ricalca un intero anello lo sostituisce completamente.

I poligoni sono elaborati in parallelo (`#pragma omp parallel for`). Ogni thread crea il proprio
`GEOSContextHandle_t`. L'indice delle linee è uno solo, costruito una volta e condiviso in sola
lettura (`src/algo/box_tree.h`, R-tree statico STR). Non si usa l'`STRtree` di GEOS perché si
costruisce in modo pigro alla prima query e non garantisce query concorrenti. Il risultato è
deterministico e non dipende dal numero di thread.

Prestazioni indicative (4 thread, griglia di poligoni con lati da 200 vertici e linee da 7.500
vertici che attraversano tutto il dataset): 22.500 poligoni (74 MB di .shp) in circa 1,9 s in
totale, contro i 79 s della prima versione, con risultato identico. Il comando stampa le statistiche
(anelli modificati, tratti sostituiti, tratti scartati perché ambigui).

#### Limiti noti

* Le linee dovrebbero essere *nodate*: dove due linee si incontrano dovrebbero condividere il vertice.
  Se due linee si incrociano senza un vertice comune, l'angolo del poligono conserva il vertice della
  prima linea applicata e il risultato può essere non valido. Usare `--on-invalid` e
  `geometron info --check-valid` per controllare.
* Se una linea si allontana dal bordo, il tratto agganciato termina all'ultimo vertice della linea
  entro tolleranza (non si inseriscono punti di intersezione).
* Le M vengono ignorate. Le Z vengono mantenute. I vertici inseriti da una linea 2D in un poligono Z hanno z = 0.

### `flow`

```
geometron flow --area regione.shp --rivers fiumi.shp --output fiumi_flusso.shp [--cells bacini.shp]
```

| opzione | descrizione |
|---|---|
| `-a, --area LAYER` | area di studio (es. la regione); più poligoni vengono uniti |
| `-r, --rivers LAYER` | grafo dei fiumi: linee semplici orientate nel senso di scorrimento (dal primo all'ultimo vertice) |
| `-o, --output LAYER` | i fiumi con due campi in più: area del bacino locale e flusso accumulato |
| `-c, --cells LAYER` | (facoltativo) il bacino locale di ogni linea come poligono, per controllo |
| `-f, --field NOME` | campo del flusso (default `FLUSSO`) |
| `--area-field NOME` | campo dell'area locale (default `AREA_LOC`, vuoto = non scriverlo) |
| `-s, --step DIST` | passo di campionamento delle linee (default 0 = automatico, circa 200.000 punti) |
| `--node-tolerance DIST` | estremi più vicini di così sono lo stesso nodo (default 0 = solo coincidenti) |

Come funziona:

1. **Bacino locale** (terreno piatto): ogni tratto di fiume riceve la parte dell'area di studio
   più vicina a lui che a qualunque altro tratto, cioè la sua cella nel diagramma di Voronoi dei
   segmenti. Il Voronoi dei segmenti viene approssimato campionando le linee a passo costante
   (punti sempre interni alle linee, così le giunzioni non vengono duplicate), calcolando il
   Voronoi dei punti con GEOS (`GEOSVoronoiDiagram_r`), ritagliando le celle sull'area (in
   parallelo) e sommando le aree delle celle di ogni linea. Le aree locali coprono tutta l'area
   di studio; più il passo è piccolo rispetto alla distanza tra i fiumi, più il risultato si
   avvicina al Voronoi esatto dei segmenti.
2. **Flusso**: i nodi sono gli estremi delle linee. In ordine da monte a valle,
   `flusso = area locale + afflusso del nodo iniziale / numero di rami uscenti`; l'afflusso di
   un nodo è la somma dei flussi dei rami che vi arrivano. A una biforcazione il flusso si
   divide quindi in parti uguali; alla foce il flusso è l'area di tutto il bacino a monte.
   I cicli (versi incoerenti) vengono segnalati e chiusi con l'afflusso disponibile.

Le multilinee vengono trattate come archi separati: la feature riceve la somma delle aree e il
flusso massimo delle sue parti. Le aree sono nelle unità del layer al quadrato. Prova su un
reticolo sintetico di 90.000 tratti con un'area da 20.000 vertici: circa 2,7 s.

### `info`

```
geometron info [--check-valid] LAYER
geometron info catasto.gdb          (elenco delle feature class della geodatabase)
```

Mostra il formato, il tipo, il numero di feature, l'estensione, il sistema di riferimento e i campi. Con `--check-valid` conta le
geometrie non valide secondo GEOS (con `-v` mostra anche il motivo).

## Aggiungere un comando

Un comando **descrive i propri parametri**: dalla stessa descrizione vengono generati il parser
della riga di comando, l'help e i controlli dell'interfaccia grafica.

1. Creare `src/commands/<nome>_command.{h,cpp}` con una classe derivata da `geometron::Command`:
   `name()` (nome CLI), `title()` (nome nella GUI), `summary()`, `description()`, `params()` ed
   `execute()`. Per esempio:
   ```cpp
   std::vector<ParamSpec> BufferCommand::params() const {
       ParamSpec in;  in.name = "input";  in.short_name = 'i'; in.kind = ParamKind::InputLayer;
                      in.label = "Layer"; in.help = "layer da elaborare"; in.required = true;
       ParamSpec d;   d.name = "distance"; d.short_name = 'd'; d.kind = ParamKind::Real;
                      d.label = "Distanza"; d.help = "distanza del buffer"; d.required = true;
       ParamSpec out; out.name = "output"; out.short_name = 'o'; out.kind = ParamKind::OutputLayer;
                      out.label = "Uscita"; out.help = "layer di uscita"; out.required = true;
       return { in, d, out };
   }

   int BufferCommand::execute(const ParamValues& v, RunContext& rc) {
       GeosContext ctx;                                       // contesto GEOS del thread principale
       io::Layer layer = io::load_layer(ctx, v.get("input")); // shapefile o FileGDB
       const double d = v.get_real("distance");
       // ... elaborazione con le funzioni GEOS *_r (in parallelo: un GeosContext per thread),
       //     rc.progress(...) per l'avanzamento, rc.cancelled() per l'interruzione,
       //     rc.info / rc.warning / rc.detail per i messaggi ...
       io::save_layer(ctx, v.get("output"), layer, rc.options.overwrite);
       return 0;
   }
   ```
   Tipi di parametro: `InputLayer`, `OutputLayer`, `Real`, `Integer`, `Text`, `Choice` (con
   `choices`), `Flag`. `required`, `default_value` e i controlli numerici sono gestiti da `validate()`.
2. Registrarlo in `src/commands/builtin_commands.cpp`.
3. Aggiungere i file a `vs/geometron_lib.vcxproj` (e `.filters`) e a `CMakeLists.txt`.

Comando e interfaccia grafica lo mostrano subito, con i suoi parametri.

## Libreria shapefile

È ispirata alle classi `rc_shp`/`rc_dbf` di Claudio Rocchini, riscritte per produrre e consumare
geometrie GEOS. Rispetto all'originale:

* **shp/shx**: il range Z nel calcolo di `content_length` viene contato come double (l'originale usava int32).
  `PointZ` include la M obbligatoria. Gli altri tipi Z leggono la M opzionale. Tutti i `fopen`, `fread`
  e `fwrite` sono controllati e le letture verificano i limiti, quindi un file troncato dà un errore
  invece di letture fuori buffer. Senza `.shx` gli offset vengono ricostruiti scorrendo il `.shp`.
  Nessun `exit()` dentro la libreria. `change_extension` non si confonde con i punti nei nomi delle cartelle.
* **poligoni**: in lettura gli anelli sono classificati per orientamento (esterni orari, buchi
  antiorari) e ogni buco viene assegnato al più piccolo anello esterno che lo contiene. Il risultato
  è `Polygon` o `MultiPolygon`. In scrittura l'orientamento viene sempre forzato secondo la specifica.
  Le parti multiple sono gestite anche per le linee (`MultiLineString`).
* **dbf**: gli attributi sono letti in una tabella generica (interi, reali, testi, date, booleani),
  comune a tutti i formati. I testi sono convertiti in UTF-8 secondo il `.cpg` o il byte di codepage
  (UTF-8, Windows-1252, Latin-1); in scrittura si usa la codifica d'origine e si scrive sempre il `.cpg`.
  I nomi dei campi mantengono maiuscole e minuscole (troncati a 10 caratteri e resi univoci se
  servono). I numeri sono scritti allineati a destra e senza overflow (`my_ftoa` scriveva il
  terminatore oltre il campo), riducendo i decimali se il valore non entra. I dati partono da
  `header_size` (header con byte extra).
* **tipi Esri estesi**: in lettura sono accettati anche i tipi usati nelle geodatabase
  (Z senza M e "general" con archi di curva, di cui si usano i vertici).

## Test

`geometron_tests` (anche come progetto nella soluzione) verifica: roundtrip dbf; roundtrip shp di
poligoni con buchi, multipoligoni, linee Z e PointZ; lettura senza `.shx`; snap su un lato, su un
confine condiviso tra due poligoni (copertura senza buchi o sovrapposizioni), snap parziale, due
linee che si incontrano in un angolo, buco agganciato a una linea chiusa, griglia di poligoni con
linee che proseguono oltre gli angoli; flusso (biforcazioni equidivise, confluenze, tolleranza
dei nodi, cicli) e comando `flow` (area tutta assegnata, simmetria, bacini validi); comando `snap` end-to-end
con conservazione degli attributi e rifiuto di sovrascrivere senza `-y`; percorsi dei layer e
parametri dei comandi (obbligatori, numeri, scelte, argomento posizionale). Se compilato con la
FileGDB API: scrittura/lettura di una tabella `.gdb` (multipoligoni con buchi, geometrie nulle,
interi a 64 bit, testi UTF-8, date, booleani, sistema di riferimento e griglia), sovrascrittura,
elenco delle tabelle e `snap` tra shapefile e `.gdb`.

`geometron_tests --write-samples DIR` rigenera i dati di `data/sample`.
