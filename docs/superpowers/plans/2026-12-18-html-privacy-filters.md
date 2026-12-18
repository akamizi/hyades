# Filtri privacy HTML — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ripulire i link prima dell'apertura e separare i pixel traccianti dalle immagini remote normali, aggiornando poi il README con tutte le differenze di Hyades rispetto a GrumpyDove.

**Architecture:** Due header-only, funzioni pure testabili (`link_clean.h` per gli URL) e scanner DOM dentro `HtmlView` (`html_view.h`) che espone `remote()` e `trackers()`. `qt_shim.cpp` collega la pulizia a `followLink` e separa i pulsanti **Load** / **Load Trackers** nella barra delle immagini. Il README riceve una sezione dedicata alle novità Hyades.

**Tech Stack:** Ada 2022, C++17, Qt 6 Core/Widgets, litehtml, test standalone C++ in `make check`.

**Spec:** `docs/superpowers/specs/2026-12-18-html-privacy-filters-design.md`

## Global Constraints

- Nessuna nuova dipendenza, nessuna richiesta di rete aggiuntiva.
- Solo schemi `http`, `https`, `mailto` in `followLink`.
- Limite attuale di 50 URL remoti complessivi mantenuto.
- Le immagini remote restano bloccate finché l'utente non chiede il caricamento; l'opzione automatica non scarica mai i tracker.
- Hyades resta un fork di GrumpyDove di Uriel Fanelli; ogni commit cita il programma originale e ringrazia l'autore. Nessuna citazione di Claude nei commit.
- Non toccare mail o configurazioni reali; `make check` deve passare.

## Review Focus

- URL con parametri codificati, frammento e parametri non di tracking: devono restare intatti e nell'ordine originale.
- Catena di redirect o destinazione non valida: scompatto al massimo 3 passi, fallback all'URL corrente, mai aprire uno schema non sicuro.
- `<img>` con una sola dimensione, dimensione grande o URL relativo: non deve diventare tracker; le immagini CSS senza dimensioni restano remote normali.
- Stesso URL visto due volte o limite di 50 URL tra `remote()` e `trackers()`: nessun duplicato e nessun superamento del limite.
- Download automatico con tracker presenti: deve partire solo **Load** e lasciare **Load Trackers** disponibile.

---

### Task 1: Pulizia dei link (`src/link_clean.h`) con test

**Files:**
- Create: `src/link_clean.h`
- Create: `tests/privacy_test.cpp`
- Modify: `Makefile`

**Interfaces:**
- Consumes: niente.
- Produces:
  ```cpp
  struct CleanLink { QString url; QString original; bool changed = false; };
  inline CleanLink cleanLink(const QString &url);
  ```

- [ ] **Step 1: Write the failing test**

Create `tests/privacy_test.cpp` con questi casi (usare `CHECK` come `tests/html_view_test.cpp`, `QCoreApplication` non necessario per `QUrl`):

```cpp
#include <QString>
#include <cstdio>
#include "link_clean.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static void plain_and_mailto_unchanged() {
  auto a = cleanLink("https://example.com/a?id=7#top");
  CHECK(!a.changed);
  CHECK(a.url == "https://example.com/a?id=7#top");
  CHECK(a.original == "https://example.com/a?id=7#top");
  auto b = cleanLink("mailto:user@example.com?subject=hi");
  CHECK(!b.changed && b.url == "mailto:user@example.com?subject=hi");
  auto c = cleanLink("javascript:alert(1)");
  CHECK(!c.changed && c.url == "javascript:alert(1)");
}

static void tracking_parameters_removed() {
  auto a = cleanLink("https://example.com/page?utm_source=news&id=7&fbclid=abc#top");
  CHECK(a.changed);
  CHECK(a.url == "https://example.com/page?id=7#top");
  CHECK(a.original == "https://example.com/page?utm_source=news&id=7&fbclid=abc#top");
  auto b = cleanLink("https://example.com/page?UTM_Medium=x&gclid=1&mc_cid=2");
  CHECK(b.changed && b.url == "https://example.com/page");
  auto c = cleanLink("https://example.com/page?elqTrackId=1&keep=1");
  CHECK(c.changed && c.url == "https://example.com/page?keep=1");
}

static void safe_links_and_redirects_unwrapped() {
  auto a = cleanLink("https://nam10.safelinks.protection.outlook.com/?url=https%3A%2F%2Fexample.com%2Fpage%3Futm_source%3Dmail%26id%3D7&data=x");
  CHECK(a.changed && a.url == "https://example.com/page?id=7");
  auto b = cleanLink("https://www.google.com/url?url=https%3A%2F%2Fexample.com%2F&sa=D");
  CHECK(b.changed && b.url == "https://example.com/");
  auto c = cleanLink("https://smex-ctp.trendmicro.com/wis/clicktime/v1/query?url=https%3A%2F%2Fexample.com%2Ftarget&x=1");
  CHECK(c.changed && c.url == "https://example.com/target");
  auto d = cleanLink("https://urldefense.com/v3/__https://example.com/a?b=1__;!!ABC!xyz$");
  CHECK(d.changed && d.url == "https://example.com/a?b=1");
  auto e = cleanLink("https://tracker.example/r?redirect=https%3A%2F%2Fexample.com%2Ftarget%3Futm_campaign%3Dx");
  CHECK(e.changed && e.url == "https://example.com/target");
  auto f = cleanLink("https://tracker.example/r?redirectUrl=aHR0cHM6Ly9leGFtcGxlLmNvbS9wYXRoP3V0bV9zb3VyY2U9eCZpZD05");
  CHECK(f.changed && f.url == "https://example.com/path?id=9");
}

static void bad_redirect_falls_back() {
  auto a = cleanLink("https://tracker.example/r?redirect=not-a-url&utm_source=x");
  CHECK(a.changed && a.url == "https://tracker.example/r?redirect=not-a-url");
  auto b = cleanLink("https://tracker.example/r?redirect=javascript%3Aalert(1)");
  CHECK(!b.changed && b.url == "https://tracker.example/r?redirect=javascript%3Aalert(1)");
}

int main() {
  plain_and_mailto_unchanged();
  tracking_parameters_removed();
  safe_links_and_redirects_unwrapped();
  bad_redirect_falls_back();
  if (failures) { std::fprintf(stderr, "privacy_test: %d failed\n", failures); return 1; }
  std::printf("privacy_test: all passed\n");
  return 0;
}
```

- [ ] **Step 2: Add `privacy_test` to `make check` and run it to verify it fails**

In `Makefile`, before `$(MAKE) all`, add a compile+run block:
`g++ -std=c++17 -fPIC -g -Isrc -I$(QT_INCLUDE) -I$(QT_INCLUDE)/QtCore tests/privacy_test.cpp -o obj/privacy_test -lQt6Core` then `./obj/privacy_test`.
Run `make check`; expected compile failure: `link_clean.h: No such file or directory`.

- [ ] **Step 3: Implement `src/link_clean.h`**

Header-only (`inline` functions, include `<QUrl>`, `<QUrlQuery>`, `<QString>`, `<QByteArray>`). Implementazione:
- `cleanLink` conserva `original = url`; lavora su `url.trimmed()`.
- Solo `http`/`https`/`mailto`; `mailto:` e schemi altri restituiti invariati.
- Fino a 3 giri di scompatto: SafeLinks (`safelinks.protection.outlook.com`, query `url`), Trend Micro (`smex-ctp.trendmicro.com` + path `/wis/clicktime/v1/query`, query `url`), Google (`www.google.*`, query `url`), urldefense (`urldefense.com`, estratto dalla stringa grezza tra `/v3/__` e `__;`), query `redirect` o `redirectUrl` (quest'ultimo base64 URL-safe, poi eventualmente percent-decoded). Accetta solo un risultato `http`/`https` valido, altrimenti lascia l'URL corrente e ferma il ciclo.
- Rimuove i parametri di tracking senza distinzione di maiuscole: prefissi `utm_`, `elq`; nomi `fbclid`, `gclid`, `gclsrc`, `dclid`, `msclkid`, `mc_cid`, `mc_eid`, `_ga`, `igshid`, `yclid`, `twclid`, `_hsenc`, `__hssc`, `__hstc`, `__hsfp`, `hsCtaTracking`, `mkt_tok`, `vero_id`, `s_cid`, `wickedid`, `_openstat`. Preserva ordine, valori, frammento; se vuoto toglie la query.
- `changed` è vero se è avvenuto uno scompatto o è stato tolto almeno un parametro.

- [ ] **Step 4: Run `make check`**

Expected: `privacy_test: all passed` (e gli altri test esistenti passano). Correggere fino a verde.

- [ ] **Step 5: Commit**

```bash
git add src/link_clean.h tests/privacy_test.cpp Makefile
git commit -m "Hyades: clean tracking parameters and redirect wrappers from links" -m "Based on GrumpyDove by Uriel Fanelli; thanks to the original author."
```

---

### Task 2: Usare `cleanLink` in `followLink`

**Files:**
- Modify: `src/qt_shim.cpp`

**Interfaces:**
- Consumes: `CleanLink cleanLink(const QString &)` da `src/link_clean.h`.
- Produces: comportamento di `followLink` con conferma URL pulito/originale e cronologia pulita.

- [ ] **Step 1: Include l'header e modificare `followLink`**

Aggiungere `#include "link_clean.h"` in cima a `src/qt_shim.cpp`. In `followLink`:
- chiamare `cleanLink(url)`;
- se l'URL pulito non ha schema `http`/`https`/`mailto`, ricadere sull'originale;
- messaggio di conferma: `"Open this address?\n\n" + pulito.left(500)`, più `"\n\nOriginal: " + originale.left(500)` solo se `changed`;
- aprire l'URL pulito e chiamare `noteLink(pulito)` se non è `mailto`.

- [ ] **Step 2: Build e verifica**

Run: `make all`
Expected: build senza errori. (La finestra di conferma non è coperta dai test headless: verifica a mano che un link con `utm_source` mostri entrambi gli indirizzi e apra quello pulito.)

- [ ] **Step 3: Commit**

```bash
git add src/qt_shim.cpp
git commit -m "Hyades: open links after removing tracking parameters and redirects" -m "Based on GrumpyDove by Uriel Fanelli; thanks to the original author."
```

---

### Task 3: Classificazione tracker in `HtmlView` ed elenchi separati

**Files:**
- Modify: `src/html_view.h`
- Modify: `tests/html_view_test.cpp`

**Interfaces:**
- Consumes: DOM litehtml (`doc_->root()`, `get_tagName()`, `get_attr()`).
- Produces:
  ```cpp
  const QStringList &remote() const;    // immagini remote normali
  const QStringList &trackers() const;  // immagini remote sospette
  static bool isTrackingImage(const QString &src, const QString &width,
                              const QString &height, const QString &style,
                              const QString &cssClass);
  ```

- [ ] **Step 1: Scrivere i test in `tests/html_view_test.cpp`**

Aggiungere test:
- `isTrackingImage` vero per `1x1`, `0x0`, `1px x 1px`, area 25 (`5x5`), `max-width:1px`, classe `cloudmagic-smart-beacon`, host `www.google-analytics.com` e `sub.google-analytics.com`;
- falso per `2x13` (26), `max-width:2px`, host `notgoogle-analytics.com`, immagine normale `600x400`, una sola dimensione presente (`width="1"` senza height), URL relativo;
- `HtmlView` con HTML contenente foto normale, pixel `google-analytics.com` 1x1, pixel `tiny.gif` 1x1, foto normale duplicata, `cid:abc`: dopo `v.resize(400,200); v.heightForWidthDone(400);` verificare `remote() == {"https://example.com/photo.png"}` e `trackers() == {"https://www.google-analytics.com/pixel.png", "https://example.com/tiny.gif"}`;
- immagine di sfondo CSS `https://example.com/bg.png` (se litehtml la passa a `load_image`): deve stare in `remote()`, non in `trackers()`; se litehtml non la carica nel test, coprirla nella verifica manuale.

- [ ] **Step 2: Run `make check` per verificare il fallimento**

Run: `make check`
Expected: compilazione fallisce perché `trackers()`/`isTrackingImage` non esistono.

- [ ] **Step 3: Implementare in `src/html_view.h`**

- Aggiungere `static bool isTrackingImage(...)` pubblica con i criteri della spec: classe `cloudmagic-smart-beacon`; `max-width`/`max-height` in stile inline ≤ 1 px; `width`/`height` attributi numerici (con `px` opzionale) entrambi presenti, zero equiparato all'altra dimensione, area ≤ 25; host `google-analytics.com` o sottodominio.
- Aggiungere `void scanTrackers()` privata, chiamata nel costruttore dopo `createFromString`: attraversa ricorsivamente il DOM da `doc_->root()`, per ogni `img` con `src` `https://` (case-insensitive) e `isTrackingImage` inserisce il `src` trimmed in `QSet<QString> tracker_keys_`.
- Aggiungere membri `QSet<QString> tracker_keys_; QStringList trackers_;` e getter `trackers()`; `load_image` mette gli https nel vettore giusto (`trackers_` se in `tracker_keys_`), evitando duplicati tra i due elenchi e rispettando il limite totale di 50 URL.

- [ ] **Step 4: Run `make check`**

Expected: `html_view_test: all passed` e gli altri test passano.

- [ ] **Step 5: Commit**

```bash
git add src/html_view.h tests/html_view_test.cpp
git commit -m "Hyades: tell tracking pixels from ordinary remote images" -m "Based on GrumpyDove by Uriel Fanelli; thanks to the original author."
```

---

### Task 4: Barra immagini con Load e Load Trackers

**Files:**
- Modify: `src/qt_shim.cpp`

**Interfaces:**
- Consumes: `HtmlView::remote()`, `HtmlView::trackers()`.
- Produces: barra remote con due azioni separate e download automatico che salta i tracker.

- [ ] **Step 1: Modificare il punto di creazione della barra**

In `openMessage`, mostrare la barra se `!view->remote().isEmpty() || !view->trackers().isEmpty()`.

- [ ] **Step 2: Riscrivere `remoteBar`**

- `normal = view->remote()`, `track = view->trackers()`, `total = normal.size() + track.size()`.
- Etichetta iniziale: `Remote images blocked: T` oppure `Remote images blocked: T (M trackers)` dove `T` è il totale e `M` i tracker.
- Pulsante **Load** solo se `normal` non è vuoto; **Load Trackers** solo se `track` non è vuoto; aggiungerli a destra dopo lo stretch.
- Estrarre un lambda locale che esegue il fetch (stesso `gd_fetch_https`, stessi limiti 5 MiB/immagine, 25 MiB totali, stesso `online()`), con parametri lista, descrizione e flag tracker; disabilita entrambi i pulsanti durante il lavoro e li riabilita a fine lavoro quelli ancora applicabili.
- Etichette dopo **Load**: senza tracker `Remote images loaded: L` / `Remote images: L loaded, F not (why)`; con tracker ancora bloccati aggiungere `; M trackers blocked`.
- Etichette durante/dopo **Load Trackers**: `Loading M trackers...`, poi `Trackers loaded: L` / `Trackers: L loaded, F not (why)`.
- Con `automatic && !offline_`: se esiste il pulsante **Load**, invocarlo via `QMetaObject::invokeMethod`; se esistono solo tracker, non invocare nulla.

- [ ] **Step 3: Build e verifica**

Run: `make check` e `make all`
Expected: test verdi e build riuscita. Smoke test offscreen: avviare il binario con timeout breve verificando che resti in esecuzione (exit 124) senza toccare configurazioni reali.

- [ ] **Step 4: Commit**

```bash
git add src/qt_shim.cpp
git commit -m "Hyades: load remote images without automatically fetching trackers" -m "Based on GrumpyDove by Uriel Fanelli; thanks to the original author."
```

---

### Task 5: README — sezione dedicata alle novità di Hyades

**Files:**
- Modify: `README.md`
- Include (già creati): `docs/superpowers/specs/2026-12-18-html-privacy-filters-design.md`, `docs/superpowers/plans/2026-12-18-html-privacy-filters.md`

**Interfaces:**
- Consumes: niente.
- Produces: sezione README che elenca tutte le differenze rispetto a GrumpyDove, evidenziata a parte.

- [ ] **Step 1: Aggiungere in `README.md` la sezione `## Hyades changes from GrumpyDove`**

Posizionarla subito dopo il paragrafo del fork, prima della descrizione generale, con una frase introduttiva che ringrazia ancora GrumpyDove/Uriel Fanelli. Elencare, in gruppi chiari:

- **Identità e pacchetti**: nome Hyades per programma, binario, pacchetti deb/rpm/AppImage, desktop entry, finestra e icona; impostazioni e dati in `~/.local/share/Hyades`, log in `~/.local/state/Hyades/hyades.log`; variabili `HYADES_MAIL`, `HYADES_CA_FILE`, `HYADES_IMAP_TRACE`; nuovo logo nell'About, in fondo alla colonna delle mailbox e come icona desktop/finestra; compatibilità con le mailbox esistenti e gli header `X-GrumpyDove-*`.
- **IMAP più veloce e affidabile**: INBOX per prima, CONDSTORE e LIST-STATUS, UID FETCH raggruppati (fino a 10 messaggi), salto del lavoro su mailbox invariate, diagnostica opzionale `HYADES_IMAP_TRACE`; correzione del `CONSTRAINT_ERROR` in `Mail_Imap.Mark_Maps.Delete` durante Check Mail.
- **Mailbox**: voce **Delete All Messages** nel menu contestuale delle cartelle, con spostamento in Trash, supporto Undelete e avvisi per messaggi non letti/in coda.
- **Interfaccia**: finestre messaggio che ricordano posizione/dimensione e si aprono massimizzate con Zoom windows; barre del titolo e toolbar più comode e pulsanti più leggibili; finestre minimizzate sempre visibili sopra quelle massimizzate; ripristino/riattivazione dei pulsanti delle finestre iconizzate.
- **Privacy HTML (novità)**: pulizia dei link (scompatto dei redirect noti, rimozione parametri di tracking, conferma con URL pulito e originale); riconoscimento dei pixel traccianti, barra immagini che mostra conteggio totale e tracker, **Load** che scarica solo immagini normali e **Load Trackers** esplicito; l'opzione automatica non scarica mai i tracker.

Verificare con `grep -n "Hyades changes" README.md` e rileggere che ogni voce corrisponda al codice/commit (`git log --oneline 39c3f3f..HEAD` e corpo di `39c3f3f`).

- [ ] **Step 2: Run `make check`**

Expected: tutti i test passano.

- [ ] **Step 3: Commit (includendo design e piano)**

```bash
git add README.md docs/superpowers/specs/2026-12-18-html-privacy-filters-design.md docs/superpowers/plans/2026-12-18-html-privacy-filters.md
git commit -m "Hyades: document changes from GrumpyDove and privacy filters" -m "Based on GrumpyDove by Uriel Fanelli; thanks to the original author."
```
