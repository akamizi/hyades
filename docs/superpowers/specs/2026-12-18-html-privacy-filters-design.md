# Filtri privacy per il visualizzatore HTML

Data: 2026-12-18

## Intento

Riprendere due difese di FairEmail che hanno senso in Hyades senza aggiungere
superficie di rete o un motore di liste di blocco:

1. ripulire i link prima di aprirli (scompattare i redirect noti e togliere i
   parametri di tracciamento);
2. non scaricare automaticamente i pixel traccianti quando si preme **Load**
   nella barra delle immagini remote (o quando è attiva l'opzione di download
   automatico).

Hyades già non esegue script, non scarica CSS esterni e blocca tutte le
immagini remote finché non lo chiede l'utente: queste due modifiche lavorano
sopra quella base.

## Obiettivi

- Pulire i link `http`/`https` prima della conferma e dell'apertura.
- Riconoscere i pixel traccianti evidenti nel DOM litehtml e non scaricarli
  insieme alle immagini normali.
- Lasciare all'utente un'azione esplicita per scaricare anche i tracker.
- Non introdurre richieste di rete, dipendenze o liste esterne.

## Non-obiettivi

- Motore EasyPrivacy/Disconnect o liste aggiornabili.
- Sanitizzazione HTML aggiuntiva (litehtml non esegue script e le form non
  fanno nulla).
- Rilevamento dei pixel nascosti via CSS `background`/`url()` senza dimensione
  esplicita: restano immagini remote normali, bloccate come oggi.
- Trasformazione dei link `mailto:`.

## Design

### 1. Igiene dei link

Nuovo header condiviso `src/link_clean.h`, con funzioni pure su `QString` e
`QUrl`, testabili senza Qt Widgets:

```cpp
struct CleanLink {
  QString url;       // URL da aprire
  QString original;  // URL originale, com'è arrivato
  bool changed = false;
};
CleanLink cleanLink(const QString &url);
```

Passi, al massimo 3 iterazioni di scompatto:

1. Accettare solo `http`, `https`, `mailto`. `mailto:` torna invariato.
2. Scompattare i wrapper noti:
   - Outlook SafeLinks (`*.safelinks.protection.outlook.com`, parametro `url`);
   - Trend Micro (`smex-ctp.trendmicro.com`, `/wis/clicktime/v1/query`, `url`);
   - Google (`www.google.*` con parametro `url`);
   - `urldefense.com` (`/v3/__<url>__;!!...`);
   - parametri generici `redirect` e `redirectUrl` (quest'ultimo anche in
     base64 URL-safe), solo se il valore decodificato è un URL assoluto
     `http`/`https`.
   Un valore che non è un link valido viene ignorato e resta l'URL corrente.
3. Rimuovere i parametri di tracciamento dal link finale, confrontando i nomi
   senza distinzione di maiuscole: `utm_*`, `elq*`, `fbclid`, `gclid`,
   `gclsrc`, `dclid`, `msclkid`, `mc_cid`, `mc_eid`, `_ga`, `igshid`,
   `yclid`, `twclid`, `_hsenc`, `__hssc`, `__hstc`, `__hsfp`,
   `hsCtaTracking`, `mkt_tok`, `vero_id`, `s_cid`, `wickedid`, `_openstat`.
   Gli altri parametri restano nello stesso ordine; il frammento `#...` resta;
   se non resta alcun parametro, il `?` sparisce.

`followLink` usa `cleanLink` prima del controllo dello schema e della conferma:

- se l'URL è cambiato, la finestra di conferma mostra sia l'indirizzo pulito
  sia l'originale (`Original: ...`);
- apre l'indirizzo pulito; la cronologia link registra l'indirizzo pulito;
- se la pulizia produce uno schema non consentito, la pulizia viene scartata e
  si ricade sull'URL originale (che verrà comunque rifiutato da `followLink`).

### 2. Immagini traccianti

In `HtmlView`, dopo `createFromString`, si percorre il DOM litehtml
(`doc_->root()` e figli con `get_tagName()`): per ogni `<img>` remota si
decide se è sospetta. `HtmlView` espone due elenchi distinti, mantenendo
l'ordine di comparsa e il limite attuale di 50 URL complessivi:

- `remote()`: immagini remote normali;
- `trackers()`: immagini remote classificate come traccianti.

Criteri conservativi, presi da FairEmail:

- attributi `width` e `height` numerici (con `px` opzionale) entrambi presenti
  e area ≤ 25 px², trattando uno zero come uguale all'altra dimensione;
- oppure `max-width`/`max-height` inline ≤ 1 px;
- oppure classe `cloudmagic-smart-beacon`;
- oppure host nella lista minima incorporata `google-analytics.com` (con
  sottodomini).

Lo stesso URL già classificato come tracker resta tracker anche se compare in
un altro punto; un URL remoto duplicato viene comunque registrato una volta
sola. Le immagini `cid:`/`data:` non entrano in nessuno dei due elenchi. Le
immagini solo CSS non hanno attributi di dimensione e restano in `remote()`.

La barra remote:

- compare se almeno uno dei due elenchi non è vuoto;
- testo iniziale: `Remote images blocked: N` oppure
  `Remote images blocked: N (M trackers)`;
- pulsante **Load**: scarica solo `remote()`, con lo stesso controllo
  online, timeout, limite di 5 MiB per immagine e 25 MiB totali di oggi;
- pulsante **Load Trackers**: presente solo se `trackers()` non è vuoto,
  scarica esplicitamente i tracker con lo stesso percorso;
- durante e dopo il caricamento l'etichetta riporta caricati/falliti e i
  tracker ancora bloccati, come oggi per gli errori;
- con l'opzione "Automatically download HTML graphics" attiva, parte solo
  **Load** (immagini normali); i tracker restano bloccati finché l'utente non
  preme **Load Trackers**.

La barra è l'unico indicatore: nel corpo del messaggio i pixel bloccati non
vengono sostituiti da un'icona.

## File toccati

- `src/link_clean.h` (nuovo, solo header)
- `src/html_view.h` (scansione DOM, elenchi `remote()`/`trackers()`)
- `src/qt_shim.cpp` (`followLink`, `remoteBar`)
- `tests/privacy_test.cpp` (nuovo) e `Makefile` (`make check`)
- `tests/html_view_test.cpp` (casi DOM/elenchi, se utili)

## Verifica

- Test unitari per `cleanLink`: link normali, `mailto:`, SafeLinks, Google,
  urldefense, `redirect`/`redirectUrl`, parametri `utm_*`/`fbclid`/Mailchimp,
  ordine dei parametri, frammento, parametri tutti rimossi, link non validi.
- Test di classificazione: 1×1, 0×0, 1×1 con `px`, area 25, area 26,
  `max-width:1px`, classe Canary/Newton, host analytics, immagine normale,
  `src` duplicata, `cid:`/`data:`, CSS background.
- Test `HtmlView`: `remote()` e `trackers()` distinti e ordinati; barra non
  testabile senza finestra principale, verificata con build e prova manuale.
- `make check` deve passare.

## Limiti noti

- I traccianti senza dimensioni piccole né host noto non vengono riconosciuti:
  restano bloccati come immagini remote normali e partono con **Load**.
- Un'immagine piccola legittima può finire tra i tracker: **Load Trackers**
  permette comunque di mostrarla.
- Lo scompatto dei link copre i wrapper elencati; un redirect proprietario
  non riconosciuto resta tale e viene mostrato nella conferma.
