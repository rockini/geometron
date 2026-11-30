# geometron

Tool a riga di comando per l'elaborazione geometrica di dati spaziali, basato sulla
libreria [GEOS](https://libgeos.org).

Ogni funzionalità è un **comando** che di norma carica uno o più layer (per ora
shapefile), esegue un'elaborazione geometrica e salva il risultato (per ora in shapefile).

* C++17, progetto **Visual Studio 2022** (`geometron.sln`, x64). C'è anche un `CMakeLists.txt` per Linux/macOS/CI.
* **GEOS solo tramite API C** (`geos_c.h`, funzioni rientranti `*_r` con `GEOSContextHandle_t`).
  L'API C++ di GEOS non viene mai usata. Il simbolo `GEOS_USE_ONLY_R_API` è definito in tutta la
  soluzione, quindi le funzioni non rientranti non sono nemmeno dichiarate.
* Lettura/scrittura shapefile (`.shp`, `.shx`, `.dbf`, più `.prj`/`.cpg`) con una libreria propria,
  senza dipendenze esterne.
* Parallelismo con **OpenMP** dove ha senso. Ogni thread ha il proprio contesto GEOS.

## Struttura

```
geometron.sln              soluzione Visual Studio 2022
vcpkg.json                 dipendenze (GEOS) per vcpkg in modalità manifest
vs/                        progetti: geometron_lib (lib statica), geometron (exe), geometron_tests (exe)
src/core/                  contesto GEOS, parser argomenti, architettura comandi
src/io/                    shapefile: shp_file (shp/shx), dbf_file (dbf), shapefile_layer (conversione <-> GEOS)
src/algo/                  algoritmi geometrici (line_snapper: snap del bordo dei poligoni su linee)
src/commands/              comandi del tool (info, snap) e registro dei comandi
src/app/main.cpp           entry point
tests/test_main.cpp        test automatici e generatore dei dati di esempio
data/sample/               dati di esempio (particelle + linee di confine)
```

## Compilazione con Visual Studio 2022

Servono il workload *Sviluppo di applicazioni desktop con C++* e GEOS ≥ 3.11 (vengono usate
`GEOSCoordSeq_copyFromBuffer_r` e `GEOSGeom_createRectangle_r`).

### GEOS in `z:\libs\GEOS` (default)

Nei tre progetti, sia in Debug sia in Release, sono già impostati:

| impostazione | valore |
|---|---|
| C/C++ › Generale › Directory di inclusione aggiuntive | `z:\libs\GEOS\include` |
| Linker › Generale › Directory librerie aggiuntive | `z:\libs\GEOS\lib` |
| Linker › Input › Dipendenze aggiuntive | `geos_c.lib` |

Basta aprire `geometron.sln`, scegliere `Release | x64` e compilare. Gli eseguibili finiscono in
`bin\x64\<Configurazione>\`. A runtime serve `geos_c.dll` (e `geos.dll`): se esiste
`z:\libs\GEOS\bin`, le DLL vengono copiate accanto all'eseguibile dopo la build, altrimenti
devono essere nel `PATH`.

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

## Uso

```
geometron [opzioni globali] <comando> [opzioni]

comandi:
  info       mostra informazioni su uno shapefile
  snap       aggancia il bordo dei poligoni ai vertici di linee vicine
  help       help generale o di un comando (geometron help snap)
  version    versione di geometron e di GEOS

opzioni globali (in qualunque posizione):
  -j, --threads N   numero di thread OpenMP (default: tutti i core)
  -v, --verbose     output dettagliato e avanzamento delle fasi (lettura, snap, scrittura)
  -q, --quiet       nessun output se non gli errori
```

### `snap`

```
geometron snap --lines confini.shp --polygons particelle.shp --tolerance 0.5 --output particelle_snap.shp
```

| opzione | descrizione |
|---|---|
| `-l, --lines FILE.shp` | layer lineare di riferimento (PolyLine / PolyLineZ / PolyLineM) |
| `-p, --polygons FILE.shp` | layer poligonale da modificare (Polygon / PolygonZ / PolygonM) |
| `-t, --tolerance DIST` | distanza massima di ricerca, nelle unità del layer |
| `-o, --output FILE.shp` | shapefile di output con gli attributi dei poligoni (`.dbf`, `.prj` e `.cpg` vengono copiati) |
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

### `info`

```
geometron info [--check-valid] file.shp
```

Mostra il tipo, il numero di feature, l'estensione e i campi. Con `--check-valid` conta le
geometrie non valide secondo GEOS (con `-v` mostra anche il motivo).

## Aggiungere un comando

1. Creare `src/commands/<nome>_command.{h,cpp}` con una classe derivata da `geometron::Command`
   (`name`, `summary`, `help`, `run`). Lo schema tipico di `run` è:
   ```cpp
   GeosContext ctx;                                         // contesto GEOS del thread principale
   io::Layer in = io::load_shapefile(ctx, path);            // geometrie GEOS + attributi
   // ... elaborazione con le funzioni GEOS *_r (in parallelo: un GeosContext per thread) ...
   io::save_shapefile(ctx, out_path, in);
   ```
2. Registrarla in `src/commands/builtin_commands.cpp`.
3. Aggiungere i file a `vs/geometron_lib.vcxproj` (e `.filters`) e a `CMakeLists.txt`.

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
* **dbf**: i record restano byte grezzi, quindi gli attributi vengono copiati identici. I nomi dei campi
  mantengono maiuscole e minuscole. I numeri sono scritti allineati a destra e senza overflow (`my_ftoa`
  scriveva il terminatore oltre il campo). Vengono conservati il byte di codepage e il flag di
  cancellazione. I dati partono da `header_size` (header con byte extra).

## Test

`geometron_tests` (anche come progetto nella soluzione) verifica: roundtrip dbf; roundtrip shp di
poligoni con buchi, multipoligoni, linee Z e PointZ; lettura senza `.shx`; snap su un lato, su un
confine condiviso tra due poligoni (copertura senza buchi o sovrapposizioni), snap parziale, due
linee che si incontrano in un angolo, buco agganciato a una linea chiusa, griglia di poligoni con
linee che proseguono oltre gli angoli; comando `snap` end-to-end
con conservazione degli attributi.

`geometron_tests --write-samples DIR` rigenera i dati di `data/sample`.
