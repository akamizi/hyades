// An HTML message drawn with litehtml in Qt. litehtml has no script engine and
// asks for nothing on its own, and nothing is fetched here: images come from
// the message itself (cid:, data:), and the https ones from outside are only
// listed, for the window to fetch if the user asks. Style sheets from outside
// never come in.

#ifndef HTML_VIEW_H
#define HTML_VIEW_H

#include <QtWidgets>
#include <QRegularExpression>
#include <functional>
#include <litehtml.h>

class HtmlView : public QWidget, public litehtml::document_container {
 public:
  // Inline: the bytes of the message's image with this Content-ID, or none.
  using Inline = std::function<QByteArray(const QString &)>;

  explicit HtmlView(const QByteArray &html, Inline inline_image = nullptr,
                    QWidget *parent = nullptr)
      : QWidget(parent), html_(html), inline_(std::move(inline_image)) {
    QImageReader::setAllocationLimit(64);  // MB: an image bomb stays out
    setMouseTracking(true);
    setFocusPolicy(Qt::ClickFocus);  // Edit > Copy and Select All find it
    setAutoFillBackground(true);
    QPalette p = palette();
    p.setColor(QPalette::Window, Qt::white);
    setPalette(p);
    doc_ = litehtml::document::createFromString(html_.constData(), this);
    if (doc_) {
      scanTrackers();
      for (const QString &key : pending_) noteRemote(key);
    }
    pending_.clear();
  }

  ~HtmlView() override { doc_.reset(); }

  std::function<void(const QString &)> link_clicked;

  // The https images the message names, at most 50 together, none fetched:
  // ordinary remote images and the ones that look like tracking pixels.
  const QStringList &remote() const { return remote_; }
  const QStringList &trackers() const { return trackers_; }

  // FairEmail's conservative signs of a tracking image: tiny explicit size,
  // a 1 px CSS max dimension, a known beacon class or analytics host.
  static bool isTrackingImage(const QString &src, const QString &width,
                              const QString &height, const QString &style,
                              const QString &cssClass) {
    if (!src.trimmed().startsWith("https://", Qt::CaseInsensitive))
      return false;

    const QStringList classes =
        cssClass.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
    if (classes.contains("cloudmagic-smart-beacon")) return true;

    for (const QString &part : style.split(';')) {
      const int colon = part.indexOf(':');
      if (colon < 0) continue;
      const QString key = part.left(colon).trimmed().toLower();
      QString value = part.mid(colon + 1).trimmed().toLower();
      const int important = value.indexOf("!important");
      if (important >= 0) value = value.left(important).trimmed();
      if ((key == "max-width" || key == "max-height") && value.endsWith("px")) {
        bool ok = false;
        const int px = value.chopped(2).trimmed().toInt(&ok);
        if (ok && px <= 1) return true;
      }
    }

    const auto parsePx = [](const QString &raw, int *out) {
      QString value = raw.trimmed().toLower();
      if (value.endsWith("px")) value.chop(2);
      bool ok = false;
      const int px = value.trimmed().toInt(&ok);
      if (!ok || px < 0) return false;
      *out = px;
      return true;
    };
    int w = 0, h = 0;
    if (parsePx(width, &w) && parsePx(height, &h)) {
      if (w == 0 && h != 0) w = h;
      if (w != 0 && h == 0) h = w;
      if (qint64(w) * h <= 25) return true;
    }

    const QString host = QUrl(src.trimmed()).host().toLower();
    return host == "google-analytics.com" ||
           host.endsWith(".google-analytics.com");
  }

  void addImage(const QString &src, const QImage &image) {
    if (image.isNull()) return;
    images_[src] = image;
    if (doc_ && rendered_ > 0) {
      doc_->render(rendered_);
      setMinimumHeight(doc_->height());
      collect();
    }
    update();
  }

  // The text chosen with the mouse, its lines ending in '\n'.
  QString selectedText() const {
    if (!hasSelection()) return {};
    const auto [from, to] = ordered();
    QString out;
    for (int i = from.frag; i <= to.frag; ++i) {
      const Frag &f = frags_[i];
      const int a = i == from.frag ? from.ch : 0;
      const int b = i == to.frag ? to.ch : int(f.text.size());
      if (i > from.frag) {
        const Frag &prev = frags_[i - 1];
        if (f.rect.top() >= prev.rect.bottom() - 0.5) out += '\n';
        else if (f.rect.left() > prev.rect.right() + 1 && !f.text.startsWith(' ') &&
                 !prev.text.endsWith(' '))
          out += ' ';  // two boxes on a line, the space between them not drawn
      }
      out += f.text.mid(a, b - a);
    }
    return out;
  }

  bool hasSelection() const { return anchor_.frag >= 0 && !(anchor_ == head_); }

  void copy() const {
    const QString text = selectedText();
    if (!text.isEmpty()) QGuiApplication::clipboard()->setText(text);
  }

  void selectAll() {
    if (frags_.isEmpty()) return;
    anchor_ = {0, 0};
    head_ = {int(frags_.size()) - 1, int(frags_.last().text.size())};
    update();
  }

  // A deep tree would recurse the stack away, and a huge one take forever: the
  // plain text is shown for those.
  static bool usable(const QByteArray &html) {
    if (html.isEmpty() || html.size() > 2 * 1024 * 1024) return false;
    int depth = 0;
    for (int i = 0; i + 1 < html.size(); ++i)
      if (html[i] == '<') {
        const char next = html[i + 1];
        if (next == '/') --depth;
        else if (isalpha(static_cast<unsigned char>(next))) ++depth;
        if (depth > 600) return false;
        if (depth < 0) depth = 0;
      }
    return true;
  }

  int heightForWidthDone(int width) {
    if (!doc_) return 0;
    doc_->render(width);
    return doc_->height();
  }

 protected:
  void resizeEvent(QResizeEvent *event) override {
    QWidget::resizeEvent(event);
    if (doc_ && event->size().width() != rendered_) {
      rendered_ = event->size().width();
      doc_->render(rendered_);
      setMinimumHeight(doc_->height());
      collect();
      update();
    }
  }

  void paintEvent(QPaintEvent *event) override {
    if (!doc_) return;
    QPainter painter(this);
    const QRect r = event->rect();
    // Mail is written for a white page; a dark style's palette would put its
    // black text on black, so the white is painted here, not asked of it.
    painter.fillRect(r, Qt::white);
    litehtml::position clip(r.x(), r.y(), r.width(), r.height());
    doc_->draw(reinterpret_cast<litehtml::uint_ptr>(&painter), 0, 0, &clip);
    if (!hasSelection()) return;
    // The selection over the text, see-through so the text stays readable.
    QColor mark = palette().color(QPalette::Highlight);
    mark.setAlpha(110);
    const auto [from, to] = ordered();
    for (int i = from.frag; i <= to.frag; ++i) {
      const Frag &f = frags_[i];
      if (!f.rect.intersects(r)) continue;
      const qreal x0 = f.rect.left() + advance(f, i == from.frag ? from.ch : 0);
      const qreal x1 = f.rect.left() + advance(f, i == to.frag ? to.ch : int(f.text.size()));
      painter.fillRect(QRectF(x0, f.rect.top(), x1 - x0, f.rect.height()), mark);
    }
  }

  void mouseMoveEvent(QMouseEvent *event) override {
    const QPoint at = event->position().toPoint();
    if (doc_ && doc_->on_mouse_over(at.x(), at.y(), at.x(), at.y(), redrawn)) update();
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
      head_ = positionAt(event->position());
      for (QWidget *w = parentWidget(); w; w = w->parentWidget())
        if (auto *area = qobject_cast<QScrollArea *>(w)) {
          area->ensureVisible(at.x(), at.y(), 0, 20);
          break;
        }
      update();
    }
  }

  void mousePressEvent(QMouseEvent *event) override {
    const QPoint at = event->position().toPoint();
    if (doc_ && doc_->on_lbutton_down(at.x(), at.y(), at.x(), at.y(), redrawn)) update();
    if (event->button() == Qt::LeftButton) {
      anchor_ = head_ = positionAt(event->position());
      dragging_ = true;
      update();
    }
  }

  void mouseReleaseEvent(QMouseEvent *event) override {
    const QPoint at = event->position().toPoint();
    if (event->button() == Qt::LeftButton) dragging_ = false;
    // A drag that chose text over a link does not follow the link.
    if (hasSelection()) return;
    if (doc_ && doc_->on_lbutton_up(at.x(), at.y(), at.x(), at.y(), redrawn)) update();
  }

  void contextMenuEvent(QContextMenuEvent *event) override {
    QMenu menu(this);
    menu.addAction("&Copy", [this] { copy(); })->setEnabled(hasSelection());
    menu.addAction("Select &All", [this] { selectAll(); });
    menu.exec(event->globalPos());
  }

  // Whatever litehtml says changed: the whole view is drawn again, it is cheap.
  const std::function<void(const litehtml::position &)> redrawn =
      [](const litehtml::position &) {};

  // ------- what litehtml asks of the screen -------

  litehtml::uint_ptr create_font(const litehtml::font_description &descr,
                                 const litehtml::document *,
                                 litehtml::font_metrics *fm) override {
    auto *font = new QFont;
    QStringList families;
    for (const QString &name : QString::fromStdString(descr.family).split(',')) {
      QString clean = name.trimmed();
      clean.remove('"').remove('\'');
      if (!clean.isEmpty()) families << clean;
    }
    families << "sans-serif";
    font->setFamilies(families);
    const float size = descr.size;
    font->setPixelSize(size > 0 ? qMax(1, qRound(size)) : 16);
    font->setWeight(static_cast<QFont::Weight>(qBound(1, descr.weight, 1000)));
    font->setItalic(descr.style == litehtml::font_style_italic);
    font->setUnderline(descr.decoration_line & litehtml::text_decoration_line_underline);
    font->setOverline(descr.decoration_line & litehtml::text_decoration_line_overline);
    font->setStrikeOut(descr.decoration_line & litehtml::text_decoration_line_line_through);
    const QFontMetrics metrics(*font);
    if (fm) {
      fm->font_size = font->pixelSize();
      fm->ascent = metrics.ascent();
      fm->descent = metrics.descent();
      fm->height = metrics.height();
      fm->x_height = metrics.xHeight();
      fm->ch_width = metrics.horizontalAdvance('0');
    }
    return reinterpret_cast<litehtml::uint_ptr>(font);
  }

  void delete_font(litehtml::uint_ptr font) override {
    delete reinterpret_cast<QFont *>(font);
  }

  litehtml::pixel_t text_width(const char *text, litehtml::uint_ptr font) override {
    return float(QFontMetricsF(*reinterpret_cast<QFont *>(font))
                     .horizontalAdvance(QString::fromUtf8(text)));
  }

  void draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr font,
                 litehtml::web_color color, const litehtml::position &pos,
                 const litehtml::clipping *clip) override {
    const QFont &f = *reinterpret_cast<QFont *>(font);
    if (collecting_) {
      frags_.append({rectOf(pos), QString::fromUtf8(text), f});
      return;
    }
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    painter->setFont(f);
    painter->setPen(colorOf(color));
    painter->drawText(QPointF(float(pos.x), float(pos.y) + QFontMetricsF(f).ascent()),
                      QString::fromUtf8(text));
  }

  litehtml::pixel_t pt_to_px(float pt) const override { return pt * 96.0f / 72.0f; }
  litehtml::pixel_t get_default_font_size() const override { return 14; }
  const char *get_default_font_name() const override { return "sans-serif"; }

  void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &m,
                        const litehtml::clipping *clip) override {
    if (collecting_) return;
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    painter->setPen(Qt::NoPen);
    painter->setBrush(colorOf(m.color));
    const QRectF box = rectOf(m.pos);
    if (m.marker_type == litehtml::list_style_type_square) painter->drawRect(box);
    else painter->drawEllipse(box);
    painter->setBrush(Qt::NoBrush);
  }

  // From the message only; an https one is noted, never fetched here; plain
  // http and anything else stay out for good.
  void load_image(const char *src, const char *, bool) override {
    const QString key = QString::fromUtf8(src);
    const QString s = key.trimmed();
    if (images_.contains(key)) return;
    QImage image;
    if (s.startsWith("cid:", Qt::CaseInsensitive)) {
      if (inline_)
        image = QImage::fromData(inline_(QUrl::fromPercentEncoding(s.mid(4).toUtf8())));
    } else if (s.startsWith("data:image/", Qt::CaseInsensitive)) {
      const int comma = s.indexOf(',');
      if (comma > 0 && s.left(comma).endsWith(";base64", Qt::CaseInsensitive))
        image = QImage::fromData(QByteArray::fromBase64(s.mid(comma + 1).toLatin1()));
    } else if (s.startsWith("https://", Qt::CaseInsensitive)) {
      // litehtml calls load_image inside createFromString, before doc_ is
      // assigned: hold those URLs until the tree can be scanned.
      if (!doc_) {
        if (pending_.size() < 50 && !pending_.contains(key)) pending_ << key;
      } else {
        if (!scanned_) scanTrackers();
        noteRemote(key);
      }
    }
    if (!image.isNull()) images_[key] = image;
  }

  void get_image_size(const char *src, const char *, litehtml::size &sz) override {
    const auto found = images_.constFind(QString::fromUtf8(src));
    sz.width = found == images_.constEnd() ? 0 : found->width();
    sz.height = found == images_.constEnd() ? 0 : found->height();
  }

  // Regular <img> images come here too, as a layer of their own.
  void draw_image(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                  const std::string &url, const std::string &,
                  const litehtml::clipping *clip) override {
    if (collecting_) return;
    const auto found = images_.constFind(QString::fromStdString(url));
    if (found == images_.constEnd()) return;
    const QRectF place = rectOf(layer.origin_box);
    const QRectF box = rectOf(layer.clip_box);
    if (place.isEmpty() || box.isEmpty()) return;
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    painter->setClipRect(box, Qt::IntersectClip);
    if (layer.repeat == litehtml::background_repeat_no_repeat) {
      painter->drawImage(place, *found);
      return;
    }
    const QPixmap tile = QPixmap::fromImage(
        found->scaled(qMax(1, qRound(place.width())), qMax(1, qRound(place.height()))));
    QRectF area = box;
    if (layer.repeat == litehtml::background_repeat_repeat_x)
      area = QRectF(box.x(), place.y(), box.width(), place.height());
    else if (layer.repeat == litehtml::background_repeat_repeat_y)
      area = QRectF(place.x(), box.y(), place.width(), box.height());
    const auto wrap = [](qreal a, qreal b) { return std::fmod(std::fmod(a, b) + b, b); };
    painter->drawTiledPixmap(area, tile,
                             QPointF(wrap(area.x() - place.x(), tile.width()),
                                     wrap(area.y() - place.y(), tile.height())));
  }

  void draw_solid_fill(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                       const litehtml::web_color &color,
                       const litehtml::clipping *clip) override {
    if (collecting_) return;
    if (color.alpha == 0) return;
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    painter->fillRect(rectOf(layer.clip_box), colorOf(color));
  }

  // Gradients come out as their colours' first stop: mail needs little more.
  void draw_linear_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                            const litehtml::background_layer::linear_gradient &g,
                            const litehtml::clipping *clip) override {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    QLinearGradient brush(QPointF(g.start.x, g.start.y), QPointF(g.end.x, g.end.y));
    for (const auto &point : g.color_points)
      brush.setColorAt(qBound(0.0f, point.offset, 1.0f), colorOf(point.color));
    painter->fillRect(rectOf(layer.clip_box), brush);
  }
  void draw_radial_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                            const litehtml::background_layer::radial_gradient &g,
                            const litehtml::clipping *clip) override {
    fillFirst(hdc, layer, g.color_points, clip);
  }
  void draw_conic_gradient(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                           const litehtml::background_layer::conic_gradient &g,
                           const litehtml::clipping *clip) override {
    fillFirst(hdc, layer, g.color_points, clip);
  }

  void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &b,
                    const litehtml::position &p, bool,
                    const litehtml::clipping *clip) override {
    if (collecting_) return;
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    const auto side = [painter](const litehtml::border &edge, float x, float y, float w,
                                float h) {
      if (float(edge.width) > 0 && edge.style != litehtml::border_style_none &&
          edge.style != litehtml::border_style_hidden)
        painter->fillRect(QRectF(x, y, w, h), colorOf(edge.color));
    };
    side(b.top, p.x, p.y, p.width, b.top.width);
    side(b.bottom, p.x, p.y + p.height - b.bottom.width, p.width, b.bottom.width);
    side(b.left, p.x, p.y, b.left.width, p.height);
    side(b.right, p.x + p.width - b.right.width, p.y, b.right.width, p.height);
  }

  // Form controls in mail do nothing: no request ever leaves from here.
  void draw_combobox_marker(litehtml::uint_ptr, const litehtml::position &,
                            const litehtml::web_color &, const litehtml::clipping *) override {}
  void draw_checkbox_marker(litehtml::uint_ptr, const litehtml::position &,
                            const litehtml::web_color &, const litehtml::clipping *) override {}
  void on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) override {}

  void set_caption(const char *) override {}
  void set_base_url(const char *) override {}
  void link(const std::shared_ptr<litehtml::document> &,
            const litehtml::element::ptr &) override {}

  void on_anchor_click(const char *url, const litehtml::element::ptr &) override {
    if (link_clicked) link_clicked(QString::fromUtf8(url));
  }

  void set_cursor(const char *cursor) override {
    setCursor(QString::fromUtf8(cursor) == "pointer" ? Qt::PointingHandCursor
                                                     : Qt::ArrowCursor);
  }

  void transform_text(std::string &text, litehtml::text_transform tt) override {
    const QString s = QString::fromStdString(text);
    if (tt == litehtml::text_transform_uppercase) text = s.toUpper().toStdString();
    else if (tt == litehtml::text_transform_lowercase) text = s.toLower().toStdString();
  }

  // A style sheet from outside would be a request: it stays out.
  void import_css(std::string &text, const std::string &,
                  std::string &) override {
    text.clear();
  }

  void get_viewport(litehtml::position &viewport) const override {
    viewport = litehtml::position(0, 0, width(), height());
  }

  litehtml::element::ptr create_element(const char *, const litehtml::string_map &,
                                        const std::shared_ptr<litehtml::document> &) override {
    return nullptr;
  }

  void get_media_features(litehtml::media_features &media) const override {
    media.type = litehtml::media_type_screen;
    media.width = width();
    media.height = height();
    media.device_width = width();
    media.device_height = height();
    media.color = 8;
    media.resolution = 96;
  }

  void get_language(std::string &language, std::string &culture) const override {
    language = "en";
    culture.clear();
  }

 private:
  static QColor colorOf(const litehtml::web_color &c) {
    return QColor(c.red, c.green, c.blue, c.alpha);
  }
  static QRectF rectOf(const litehtml::position &p) {
    return QRectF(float(p.x), float(p.y), float(p.width), float(p.height));
  }

  // The painter clipped to every box litehtml clips to, for one drawing.
  struct Clipped {
    QPainter *painter;
    Clipped(QPainter *p, const litehtml::clipping *clip) : painter(p) {
      painter->save();
      litehtml::clipping::apply(clip, [this](const litehtml::position &pos,
                                             const litehtml::border_radiuses &) {
        painter->setClipRect(rectOf(pos), Qt::IntersectClip);
      });
    }
    ~Clipped() { painter->restore(); }
  };

  void fillFirst(litehtml::uint_ptr hdc, const litehtml::background_layer &layer,
                 const std::vector<litehtml::background_layer::color_point> &points,
                 const litehtml::clipping *clip) {
    if (collecting_) return;
    if (points.empty()) return;
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const Clipped clipped(painter, clip);
    painter->fillRect(rectOf(layer.clip_box), colorOf(points.front().color));
  }

  // ------- choosing text -------

  // A piece of text as litehtml draws it, in the order it draws them, which
  // is the order of the document.
  struct Frag {
    QRectF rect;
    QString text;
    QFont font;
  };
  // A place in the text: a piece, and a character in it.
  struct Pos {
    int frag = -1;
    int ch = 0;
    bool operator==(const Pos &o) const { return frag == o.frag && ch == o.ch; }
    bool operator<(const Pos &o) const {
      return frag < o.frag || (frag == o.frag && ch < o.ch);
    }
  };

  // Where every piece of text lies, after each layout: a whole drawing that
  // paints nothing.  The selection belonged to the old layout and goes.
  void collect() {
    frags_.clear();
    anchor_ = head_ = Pos{};
    if (!doc_) return;
    QImage scratch(1, 1, QImage::Format_ARGB32);
    QPainter painter(&scratch);
    litehtml::position all(0, 0, doc_->width(), doc_->height());
    collecting_ = true;
    doc_->draw(reinterpret_cast<litehtml::uint_ptr>(&painter), 0, 0, &all);
    collecting_ = false;
  }

  static qreal advance(const Frag &f, int chars) {
    return QFontMetricsF(f.font).horizontalAdvance(f.text.left(chars));
  }

  // The character of a piece nearest to x.
  static int charAt(const Frag &f, qreal x) {
    qreal before = 0;
    for (int k = 0; k < f.text.size(); ++k) {
      const qreal after = advance(f, k + 1);
      if (f.rect.left() + (before + after) / 2 > x) return k;
      before = after;
    }
    return int(f.text.size());
  }

  // The place of a point: among the pieces on its line, the nearest; above
  // or below every line, the start of the next one, or the end.
  Pos positionAt(const QPointF &p) const {
    int best = -1;
    qreal distance = 0;
    for (int i = 0; i < frags_.size(); ++i) {
      const QRectF &r = frags_[i].rect;
      if (p.y() < r.top() || p.y() >= r.bottom()) continue;
      const qreal d = p.x() < r.left() ? r.left() - p.x() : p.x() > r.right() ? p.x() - r.right() : 0;
      if (best < 0 || d < distance) {
        best = i;
        distance = d;
      }
    }
    if (best >= 0) return {best, charAt(frags_[best], p.x())};
    for (int i = 0; i < frags_.size(); ++i)
      if (frags_[i].rect.top() > p.y()) return {i, 0};
    if (frags_.isEmpty()) return {};
    return {int(frags_.size()) - 1, int(frags_.last().text.size())};
  }

  std::pair<Pos, Pos> ordered() const {
    return head_ < anchor_ ? std::pair{head_, anchor_} : std::pair{anchor_, head_};
  }

  QList<Frag> frags_;
  Pos anchor_, head_;
  bool dragging_ = false;
  bool collecting_ = false;

  void scanTrackers() {
    scanned_ = true;
    if (!doc_) return;
    std::function<void(const litehtml::element::ptr &)> visit =
        [this, &visit](const litehtml::element::ptr &el) {
          if (!el) return;
          const char *tag = el->get_tagName();
          if (tag && QString::fromLatin1(tag).compare("img", Qt::CaseInsensitive) == 0) {
            const QString src =
                QString::fromUtf8(el->get_attr("src", "")).trimmed();
            if (isTrackingImage(src,
                                QString::fromUtf8(el->get_attr("width", "")),
                                QString::fromUtf8(el->get_attr("height", "")),
                                QString::fromUtf8(el->get_attr("style", "")),
                                QString::fromUtf8(el->get_attr("class", ""))))
              tracker_keys_.insert(src);
          }
          for (const auto &child : el->children()) visit(child);
        };
    visit(doc_->root());
  }

  void noteRemote(const QString &key) {
    if (remote_.contains(key) || trackers_.contains(key)) return;
    if (remote_.size() + trackers_.size() >= 50) return;
    (tracker_keys_.contains(key.trimmed()) ? trackers_ : remote_) << key;
  }

  QByteArray html_;
  Inline inline_;
  QHash<QString, QImage> images_;
  QSet<QString> tracker_keys_;
  QStringList pending_;
  bool scanned_ = false;
  QStringList remote_;
  QStringList trackers_;
  litehtml::document::ptr doc_;
  int rendered_ = -1;
};

#endif
