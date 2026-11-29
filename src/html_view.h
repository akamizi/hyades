// An HTML message drawn with litehtml in Qt. litehtml has no script engine and
// asks for nothing on its own, and nothing is fetched here: images come from
// the message itself (cid:, data:), and the https ones from outside are only
// listed, for the window to fetch if the user asks. Style sheets from outside
// never come in.

#ifndef HTML_VIEW_H
#define HTML_VIEW_H

#include <QtWidgets>
#include <functional>
#include <litehtml.h>

class HtmlView : public QWidget, public litehtml::document_container {
 public:
  // Inline: the bytes of the message's image with this Content-ID, or none.
  using Inline = std::function<QByteArray(const QString &)>;

  explicit HtmlView(const QByteArray &html, Inline inline_image = nullptr,
                    QWidget *parent = nullptr)
      : QWidget(parent), html_(withoutFlex(html)), inline_(std::move(inline_image)) {
    QImageReader::setAllocationLimit(64);  // MB: an image bomb stays out
    setMouseTracking(true);
    setAutoFillBackground(true);
    QPalette p = palette();
    p.setColor(QPalette::Window, Qt::white);
    setPalette(p);
    doc_ = litehtml::document::createFromString(html_.constData(), this);
  }

  ~HtmlView() override { doc_.reset(); }

  std::function<void(const QString &)> link_clicked;

  // The https images the message names, at most 50, none of them fetched.
  const QStringList &remote() const { return remote_; }

  void addImage(const QString &src, const QImage &image) {
    if (image.isNull()) return;
    images_[src] = image;
    if (doc_ && rendered_ > 0) {
      doc_->render(rendered_);
      setMinimumHeight(doc_->height());
    }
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

  // litehtml lays a flex box out by laying its items out more than once, so
  // nested ones cost exponentially: a newsletter with 17 column boxes one in
  // the other kept it busy for good. Mail is written for clients without flex
  // anyway; the boxes are laid out as blocks, which is how most of them show.
  static QByteArray withoutFlex(const QByteArray &html) {
    static const QRegularExpression flex(
        "(display\\s*:\\s*)(?:-webkit-|-ms-)?(inline-)?flex(?![-\\w])",
        QRegularExpression::CaseInsensitiveOption);
    QString text = QString::fromLatin1(html);  // byte for byte, any charset
    if (!text.contains(flex)) return html;
    text.replace(flex, "\\1\\2block");
    return text.toLatin1();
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
  }

  void mouseMoveEvent(QMouseEvent *event) override {
    litehtml::position::vector boxes;
    const QPoint at = event->position().toPoint();
    if (doc_ && doc_->on_mouse_over(at.x(), at.y(), at.x(), at.y(), boxes)) update();
  }

  void mousePressEvent(QMouseEvent *event) override {
    litehtml::position::vector boxes;
    const QPoint at = event->position().toPoint();
    if (doc_ && doc_->on_lbutton_down(at.x(), at.y(), at.x(), at.y(), boxes)) update();
  }

  void mouseReleaseEvent(QMouseEvent *event) override {
    litehtml::position::vector boxes;
    const QPoint at = event->position().toPoint();
    if (doc_ && doc_->on_lbutton_up(at.x(), at.y(), at.x(), at.y(), boxes)) update();
  }

  // ------- what litehtml asks of the screen -------

  litehtml::uint_ptr create_font(const char *face, int size, int weight,
                                 litehtml::font_style italic, unsigned int decoration,
                                 litehtml::font_metrics *fm) override {
    auto *font = new QFont;
    QStringList families;
    for (const QString &name : QString::fromUtf8(face).split(',')) {
      QString clean = name.trimmed();
      clean.remove('"').remove('\'');
      if (!clean.isEmpty()) families << clean;
    }
    families << "sans-serif";
    font->setFamilies(families);
    font->setPixelSize(size > 0 ? size : 16);
    font->setWeight(static_cast<QFont::Weight>(qBound(1, weight, 1000)));
    font->setItalic(italic == litehtml::font_style_italic);
    font->setUnderline(decoration & litehtml::font_decoration_underline);
    font->setStrikeOut(decoration & litehtml::font_decoration_linethrough);
    const QFontMetrics metrics(*font);
    if (fm) {
      fm->ascent = metrics.ascent();
      fm->descent = metrics.descent();
      fm->height = metrics.height();
      fm->x_height = metrics.xHeight();
    }
    return reinterpret_cast<litehtml::uint_ptr>(font);
  }

  void delete_font(litehtml::uint_ptr font) override {
    delete reinterpret_cast<QFont *>(font);
  }

  int text_width(const char *text, litehtml::uint_ptr font) override {
    return QFontMetrics(*reinterpret_cast<QFont *>(font))
        .horizontalAdvance(QString::fromUtf8(text));
  }

  void draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr font,
                 litehtml::web_color color, const litehtml::position &pos) override {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const QFont &f = *reinterpret_cast<QFont *>(font);
    painter->setFont(f);
    painter->setPen(colorOf(color));
    painter->drawText(pos.x, pos.y + QFontMetrics(f).ascent(), QString::fromUtf8(text));
  }

  int pt_to_px(int pt) const override { return pt * 96 / 72; }
  int get_default_font_size() const override { return 14; }
  const char *get_default_font_name() const override { return "sans-serif"; }

  void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &m) override {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    painter->setPen(Qt::NoPen);
    painter->setBrush(colorOf(m.color));
    const QRect box(m.pos.x, m.pos.y, m.pos.width, m.pos.height);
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
      if (!remote_.contains(key) && remote_.size() < 50) remote_ << key;
    }
    if (!image.isNull()) images_[key] = image;
  }

  void get_image_size(const char *src, const char *, litehtml::size &sz) override {
    const auto found = images_.constFind(QString::fromUtf8(src));
    sz.width = found == images_.constEnd() ? 0 : found->width();
    sz.height = found == images_.constEnd() ? 0 : found->height();
  }

  // Regular <img> images come here too, as a layer with no colour.
  void draw_background(litehtml::uint_ptr hdc,
                       const std::vector<litehtml::background_paint> &bg) override {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const litehtml::background_paint &last = bg.back();
    if (last.color.alpha != 0)
      painter->fillRect(last.clip_box.x, last.clip_box.y, last.clip_box.width,
                        last.clip_box.height, colorOf(last.color));
    for (const litehtml::background_paint &layer : bg) {
      if (layer.image.empty()) continue;
      const auto found = images_.constFind(QString::fromStdString(layer.image));
      if (found == images_.constEnd()) continue;
      const QRect place(layer.position_x, layer.position_y, layer.image_size.width,
                        layer.image_size.height);
      const QRect clip(layer.clip_box.x, layer.clip_box.y, layer.clip_box.width,
                       layer.clip_box.height);
      if (place.isEmpty() || clip.isEmpty()) continue;
      painter->save();
      painter->setClipRect(clip, Qt::IntersectClip);
      if (layer.repeat == litehtml::background_repeat_no_repeat) {
        painter->drawImage(place, *found);
      } else {
        const QPixmap tile = QPixmap::fromImage(found->scaled(place.size()));
        const auto wrap = [](int a, int b) { return ((a % b) + b) % b; };
        painter->drawTiledPixmap(clip, tile,
                                 QPoint(wrap(clip.x() - place.x(), place.width()),
                                        wrap(clip.y() - place.y(), place.height())));
      }
      painter->restore();
    }
  }

  void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &b,
                    const litehtml::position &p, bool) override {
    auto *painter = reinterpret_cast<QPainter *>(hdc);
    const auto side = [painter](const litehtml::border &edge, int x, int y, int w, int h) {
      if (edge.width > 0 && edge.style != litehtml::border_style_none &&
          edge.style != litehtml::border_style_hidden)
        painter->fillRect(x, y, w, h, colorOf(edge.color));
    };
    side(b.top, p.x, p.y, p.width, b.top.width);
    side(b.bottom, p.x, p.y + p.height - b.bottom.width, p.width, b.bottom.width);
    side(b.left, p.x, p.y, b.left.width, p.height);
    side(b.right, p.x + p.width - b.right.width, p.y, b.right.width, p.height);
  }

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

  void transform_text(litehtml::string &text, litehtml::text_transform tt) override {
    const QString s = QString::fromStdString(text);
    if (tt == litehtml::text_transform_uppercase) text = s.toUpper().toStdString();
    else if (tt == litehtml::text_transform_lowercase) text = s.toLower().toStdString();
  }

  // A style sheet from outside would be a request: it stays out.
  void import_css(litehtml::string &text, const litehtml::string &,
                  litehtml::string &) override {
    text.clear();
  }

  void set_clip(const litehtml::position &pos, const litehtml::border_radiuses &) override {
    clips_.push_back(QRect(pos.x, pos.y, pos.width, pos.height));
  }
  void del_clip() override {
    if (!clips_.isEmpty()) clips_.removeLast();
  }

  void get_client_rect(litehtml::position &client) const override {
    client = litehtml::position(0, 0, width(), height());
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

  void get_language(litehtml::string &language, litehtml::string &culture) const override {
    language = "en";
    culture.clear();
  }

 private:
  static QColor colorOf(const litehtml::web_color &c) {
    return QColor(c.red, c.green, c.blue, c.alpha);
  }

  QByteArray html_;
  Inline inline_;
  QHash<QString, QImage> images_;
  QStringList remote_;
  litehtml::document::ptr doc_;
  QList<QRect> clips_;
  int rendered_ = -1;
};

#endif
