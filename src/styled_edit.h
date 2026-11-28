// Styled text, as in Eudora 7 (manual pp. 43-44, 277, 319): the body of a
// message being written, or a signature, may carry fonts, sizes, colours,
// alignment, indents, bulleted lists, links, horizontal lines and excerpts
// (quotations shown with a bar). Nothing is fetched or read on its account:
// images never come in, neither pasted nor quoted, nor go out.
//
// The HTML that leaves is written here, not by Qt, which loses excerpts and
// typewriter text, and would carry images with their file: sources. It is
// written so that Qt reads it back as it was, for drafts and signatures: an
// excerpt level is a blockquote with a 4px margin, adding up; an indent is
// -qt-block-indent, with padding for the other programs.

#ifndef STYLED_EDIT_H
#define STYLED_EDIT_H

#include <QtWidgets>

namespace styled {

// How deep a paragraph is in excerpts, 0 for none.
const int QuoteDepth = QTextFormat::UserProperty + 1;
// In the window, an excerpt level's room on the left, its bar in it.
const int QuoteStep = 12;
const QColor BarColor(0, 0, 204);

// Eudora's sizes, Small being the window's own.
struct Size {
  const char *name;
  qreal points;  // 0: the window's
};
const Size sizes[] = {{"Very Small", 8},  {"Small", 0},       {"Medium", 14},
                      {"Large", 18},      {"Larger", 24},     {"Very Large", 30},
                      {"Humongous", 36}};

inline int depthOf(const QTextBlock &b) {
  return b.blockFormat().intProperty(QuoteDepth);
}

inline void setDepth(QTextCursor &c, int depth) {
  QTextBlockFormat f = c.blockFormat();
  f.setProperty(QuoteDepth, depth);
  f.setLeftMargin(QuoteStep * depth);
  c.setBlockFormat(f);
}

inline QString fixedFamily() {
  return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
}

// The first block of the body: past the first empty line of a sheet, or the
// first of all for a signature.
inline QTextBlock bodyStart(const QTextDocument *doc, bool sheet) {
  QTextBlock b = doc->begin();
  if (!sheet) return b;
  while (b.isValid() && !b.text().trimmed().isEmpty()) b = b.next();
  return b.isValid() ? b.next() : b;
}

inline bool isRule(const QTextBlock &b) {
  return b.blockFormat().hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth);
}

// Whether a character carries a style of its own; Base is the window's font.
inline bool styledChar(const QTextCharFormat &f, const QFont &base) {
  if (f.isAnchor() && !f.anchorHref().isEmpty()) return true;
  if (f.hasProperty(QTextFormat::FontWeight) && f.fontWeight() > QFont::Normal) return true;
  if (f.fontItalic() || f.fontUnderline() || f.fontStrikeOut()) return true;
  if (f.fontFixedPitch()) return true;
  if (f.hasProperty(QTextFormat::ForegroundBrush) &&
      f.foreground().color() != QColor(Qt::black) && f.foreground().style() != Qt::NoBrush)
    return true;
  if (f.hasProperty(QTextFormat::FontPointSize) &&
      qAbs(f.fontPointSize() - base.pointSizeF()) > 0.5)
    return true;
  if (f.hasProperty(QTextFormat::FontFamilies)) {
    const QStringList families = f.fontFamilies().toStringList();
    if (!families.isEmpty() && families.first() != base.family()) return true;
  }
  return false;
}

// Eudora: "Plain text messages are always sent as just plain text."
inline bool isStyled(const QTextDocument *doc, bool sheet, const QFont &base) {
  for (QTextBlock b = bodyStart(doc, sheet); b.isValid(); b = b.next()) {
    const QTextBlockFormat f = b.blockFormat();
    if (depthOf(b) > 0 || b.textList() || f.indent() > 0 || isRule(b)) return true;
    const Qt::Alignment a = f.alignment() & Qt::AlignHorizontal_Mask;
    if (a == Qt::AlignHCenter || a == Qt::AlignRight || a == Qt::AlignJustify) return true;
    for (auto it = b.begin(); !it.atEnd(); ++it)
      if (styledChar(it.fragment().charFormat(), base)) return true;
  }
  return false;
}

// A link goes out only to the web or to an address.
inline bool safeHref(const QString &href) {
  const QString h = href.trimmed().toLower();
  return h.startsWith("https://") || h.startsWith("http://") || h.startsWith("mailto:");
}

// The plain version: excerpts as "> ", list items as "* " or "1. ", a
// link's address after its text, a horizontal line as dashes.
inline QString plainBody(const QTextDocument *doc, bool sheet) {
  QStringList lines;
  for (QTextBlock b = bodyStart(doc, sheet); b.isValid(); b = b.next()) {
    QString lead;
    for (int i = 0; i < depthOf(b); ++i) lead += "> ";
    if (isRule(b) && b.text().trimmed().isEmpty()) {
      lines << lead + QString(40, '-');
      continue;
    }
    QString indent(2 * b.blockFormat().indent(), ' ');
    QString mark;
    if (QTextList *list = b.textList()) {
      const auto style = list->format().style();
      mark = style == QTextListFormat::ListDecimal || style == QTextListFormat::ListLowerAlpha ||
                     style == QTextListFormat::ListUpperAlpha
                 ? QString::number(list->itemNumber(b) + 1) + ". "
                 : QString("* ");
      indent += QString(2 * (list->format().indent() - 1), ' ');
    }
    QString text;
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const QTextFragment fr = it.fragment();
      if (fr.charFormat().isImageFormat()) continue;
      QString part = fr.text();
      part.remove(QChar(0xfffc));
      part.replace(QChar(0xa0), ' ');
      text += part;
      const QString href = fr.charFormat().anchorHref();
      if (fr.charFormat().isAnchor() && safeHref(href) && href != part.trimmed() &&
          href != "mailto:" + part.trimmed())
        text += " <" + href + ">";
    }
    const QStringList parts = text.split(QChar(0x2028));
    for (int i = 0; i < parts.size(); ++i)
      lines << lead + indent + (i == 0 ? mark : QString(mark.size(), ' ')) + parts[i];
  }
  while (!lines.isEmpty() && lines.last().trimmed().isEmpty()) lines.removeLast();
  return lines.join('\n') + (lines.isEmpty() ? "" : "\n");
}

inline QString escaped(const QString &text) {
  QString out;
  for (const QChar ch : text) {
    if (ch == '<') out += "&lt;";
    else if (ch == '>') out += "&gt;";
    else if (ch == '&') out += "&amp;";
    else if (ch == '"') out += "&quot;";
    else if (ch == QChar(0xa0)) out += "&nbsp;";
    else if (ch == QChar(0x2028)) out += "<br>";
    else if (ch == QChar(0xfffc)) continue;
    else out += ch;
  }
  return out;
}

inline QString inlineHtml(const QTextBlock &b, const QFont &base) {
  QString out;
  for (auto it = b.begin(); !it.atEnd(); ++it) {
    const QTextFragment fr = it.fragment();
    const QTextCharFormat f = fr.charFormat();
    if (f.isImageFormat()) continue;
    QString part = escaped(fr.text());
    if (part.isEmpty()) continue;
    QString css;
    if (f.fontFixedPitch()) {
      css += "font-family:monospace;";
    } else if (f.hasProperty(QTextFormat::FontFamilies)) {
      const QStringList families = f.fontFamilies().toStringList();
      if (!families.isEmpty() && families.first() != base.family())
        css += "font-family:'" + escaped(families.first()).remove('\'') + "';";
    }
    if (f.hasProperty(QTextFormat::FontPointSize) &&
        qAbs(f.fontPointSize() - base.pointSizeF()) > 0.5)
      css += QString("font-size:%1pt;").arg(qRound(f.fontPointSize()));
    const bool link = f.isAnchor() && safeHref(f.anchorHref());
    if (f.hasProperty(QTextFormat::ForegroundBrush) && f.foreground().style() != Qt::NoBrush &&
        f.foreground().color() != QColor(Qt::black) && !link)
      css += "color:" + f.foreground().color().name() + ";";
    if (f.hasProperty(QTextFormat::FontWeight) && f.fontWeight() > QFont::Normal)
      part = "<b>" + part + "</b>";
    if (f.fontItalic()) part = "<i>" + part + "</i>";
    if (f.fontUnderline() && !link) part = "<u>" + part + "</u>";
    if (f.fontStrikeOut()) part = "<s>" + part + "</s>";
    if (!css.isEmpty()) part = "<span style=\"" + css + "\">" + part + "</span>";
    if (link) part = "<a href=\"" + escaped(f.anchorHref().trimmed()) + "\">" + part + "</a>";
    out += part;
  }
  return out;
}

// The HTML version, a whole document.
inline QString htmlBody(const QTextDocument *doc, bool sheet, const QFont &base) {
  QString out = "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"></head><body>";
  int depth = 0;
  QTextList *list = nullptr;
  const auto closeList = [&] {
    if (!list) return;
    const auto style = list->format().style();
    out += style == QTextListFormat::ListDecimal || style == QTextListFormat::ListLowerAlpha ||
                   style == QTextListFormat::ListUpperAlpha
               ? "</ol>" : "</ul>";
    list = nullptr;
  };
  for (QTextBlock b = bodyStart(doc, sheet); b.isValid(); b = b.next()) {
    const int d = depthOf(b);
    if (b.textList() != list || d != depth) closeList();
    while (depth > d) {
      out += "</blockquote>";
      --depth;
    }
    while (depth < d) {
      out += "\n<blockquote type=\"cite\" style=\"margin:0 0 0 4px;padding-left:8px;"
             "border-left:2px solid #0000cc\">";
      ++depth;
    }
    if (isRule(b) && b.text().trimmed().isEmpty()) {
      closeList();
      out += "\n<hr>";
      continue;
    }
    if (b.textList() && b.textList() != list) {
      list = b.textList();
      const auto style = list->format().style();
      out += style == QTextListFormat::ListDecimal ? "\n<ol>"
             : style == QTextListFormat::ListLowerAlpha ? "\n<ol type=\"a\">"
             : style == QTextListFormat::ListUpperAlpha ? "\n<ol type=\"A\">"
                                                        : "\n<ul>";
    }
    const QTextBlockFormat f = b.blockFormat();
    QString css;
    const Qt::Alignment a = f.alignment() & Qt::AlignHorizontal_Mask;
    if (a == Qt::AlignHCenter) css += "text-align:center;";
    else if (a == Qt::AlignRight) css += "text-align:right;";
    else if (a == Qt::AlignJustify) css += "text-align:justify;";
    if (f.indent() > 0)
      css += QString("-qt-block-indent:%1;padding-left:%2px;").arg(f.indent()).arg(40 * f.indent());
    const QString tag = list ? "li" : "div";
    QString content = inlineHtml(b, base);
    if (content.isEmpty()) content = "<br>";
    out += "\n<" + tag + (css.isEmpty() ? QString() : " style=\"" + css + "\"") + ">" + content +
           "</" + tag + ">";
  }
  closeList();
  while (depth-- > 0) out += "</blockquote>";
  return out + "</body></html>\n";
}

// After HTML of ours came in, from a draft, stationery or a signature: an
// excerpt level from its margin, an empty line as it was.
inline void ownImported(QTextDocument *doc, int from, int to) {
  QTextCursor c(doc);
  // Typewriter went out as font-family:monospace.
  for (QTextBlock b = doc->findBlock(from); b.isValid() && b.position() <= to; b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const QStringList families = it.fragment().charFormat().fontFamilies().toStringList();
      if (families.isEmpty() || families.first().compare("monospace", Qt::CaseInsensitive) != 0)
        continue;
      QTextCharFormat typewriter;
      typewriter.setFontFixedPitch(true);
      typewriter.setFontFamilies(QStringList{fixedFamily()});
      c.setPosition(it.fragment().position());
      c.setPosition(it.fragment().position() + it.fragment().length(), QTextCursor::KeepAnchor);
      c.mergeCharFormat(typewriter);
    }
  for (QTextBlock b = doc->findBlock(from); b.isValid() && b.position() <= to; b = b.next()) {
    c.setPosition(b.position());
    const int depth = qRound(b.blockFormat().leftMargin() / 4);
    QTextBlockFormat f = c.blockFormat();
    f.setTopMargin(0);
    f.setBottomMargin(0);
    f.setRightMargin(0);
    f.clearProperty(QTextFormat::BlockQuoteLevel);
    c.setBlockFormat(f);
    setDepth(c, depth);
    if (b.text() == QString(QChar(0x2028))) {
      c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
      c.removeSelectedText();
    }
  }
}

// After HTML from elsewhere came in, pasted or quoted: no images, no
// backgrounds, no margins of its own, every paragraph at Depth and those
// in its own blockquotes deeper, by Qt's 40px a level.
inline void foreignImported(QTextDocument *doc, int from, int to, int depth) {
  QTextCursor c(doc);
  // Images out, from the end so that positions hold.
  QList<int> images;
  for (QTextBlock b = doc->findBlock(from); b.isValid() && b.position() <= to; b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it)
      if (it.fragment().charFormat().isImageFormat() && it.fragment().position() >= from &&
          it.fragment().position() < to)
        for (int i = it.fragment().length() - 1; i >= 0; --i)
          images << it.fragment().position() + i;
  std::sort(images.begin(), images.end(), std::greater<int>());
  for (int at : images) {
    c.setPosition(at);
    c.setPosition(at + 1, QTextCursor::KeepAnchor);
    c.removeSelectedText();
    --to;
  }
  // Links to anywhere but the web or an address stop being links.
  for (QTextBlock b = doc->findBlock(from); b.isValid() && b.position() <= to; b = b.next())
    for (auto it = b.begin(); !it.atEnd(); ++it) {
      const QTextCharFormat f = it.fragment().charFormat();
      if (!f.isAnchor() || safeHref(f.anchorHref())) continue;
      QTextCharFormat dead;
      dead.setAnchor(false);
      dead.setAnchorHref(QString());
      c.setPosition(it.fragment().position());
      c.setPosition(it.fragment().position() + it.fragment().length(), QTextCursor::KeepAnchor);
      c.mergeCharFormat(dead);
    }
  c.setPosition(from);
  c.setPosition(qMin(to, doc->characterCount() - 1), QTextCursor::KeepAnchor);
  QTextCharFormat plain_bg;
  plain_bg.setBackground(Qt::NoBrush);
  c.mergeCharFormat(plain_bg);
  for (QTextBlock b = doc->findBlock(from); b.isValid() && b.position() <= to; b = b.next()) {
    QTextCursor one(b);
    QTextBlockFormat f = one.blockFormat();
    const int inner = f.intProperty(QTextFormat::BlockQuoteLevel) > 0
                          ? qMax(1, qRound(f.leftMargin() / 40))
                          : 0;
    f.setTopMargin(0);
    f.setBottomMargin(0);
    f.setRightMargin(0);
    f.setTextIndent(0);
    f.clearProperty(QTextFormat::BlockQuoteLevel);
    f.clearBackground();
    one.setBlockFormat(f);
    setDepth(one, depth + inner);
  }
}

// Inserts HTML of ours (Own) or from elsewhere at the cursor.
inline void insertHtml(QTextCursor &c, const QString &html, bool own, int depth = 0) {
  QTextDocument *doc = c.document();
  const int from = c.selectionStart();
  c.removeSelectedText();
  c.insertFragment(QTextDocumentFragment::fromHtml(html));
  const int to = c.position();
  if (own) ownImported(doc, from, to);
  else foreignImported(doc, from, to, depth);
}

// The body of a sheet, or a signature, in a QTextEdit of its own: nothing
// is loaded for it, a paste into the header lines is plain, an excerpt
// shows its bars.
class Edit : public QTextEdit {
 public:
  explicit Edit(bool sheet, QWidget *parent = nullptr) : QTextEdit(parent), sheet_(sheet) {
    setAcceptRichText(true);
  }

  bool sheet() const { return sheet_; }

  // Paste Special: the next paste without its styles.
  void pastePlain() {
    plain_once_ = true;
    paste();
    plain_once_ = false;
  }

  // Whether the cursor is on the header lines of a sheet.
  bool inHeader(const QTextCursor &c) const {
    if (!sheet_) return false;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
      if (b == c.block()) return !b.text().trimmed().isEmpty() || b == document()->begin();
      if (b.text().trimmed().isEmpty()) return false;
    }
    return false;
  }

 protected:
  QVariant loadResource(int, const QUrl &) override { return QVariant(); }

  bool canInsertFromMimeData(const QMimeData *source) const override {
    return source->hasText() || source->hasHtml();
  }

  QMimeData *createMimeDataFromSelection() const override {
    // Out to the clipboard: the plain text, and the HTML of ours.
    auto *data = new QMimeData;
    const QTextCursor c = textCursor();
    QString text = c.selectedText();
    text.replace(QChar(0x2029), '\n');
    text.replace(QChar(0x2028), '\n');
    data->setText(text);
    QTextDocument part;
    QTextCursor into(&part);
    into.insertFragment(c.selection());
    data->setHtml(htmlBody(&part, false, document()->defaultFont()));
    return data;
  }

  void insertFromMimeData(const QMimeData *source) override {
    QTextCursor c = textCursor();
    if (plain_once_ || inHeader(c) || !source->hasHtml()) {
      QString text = source->hasText()
                         ? source->text()
                         : QTextDocumentFragment::fromHtml(source->html()).toPlainText();
      text.replace('\r', "");
      c.insertText(text, QTextCharFormat());
      setTextCursor(c);
      return;
    }
    const int depth = depthOf(c.block());
    styled::insertHtml(c, source->html(), false, depth);
    setTextCursor(c);
  }

  void paintEvent(QPaintEvent *e) override {
    QTextEdit::paintEvent(e);
    QPainter p(viewport());
    p.setPen(QPen(BarColor, 2));
    const int dx = horizontalScrollBar()->value(), dy = verticalScrollBar()->value();
    const qreal margin = document()->documentMargin();
    QAbstractTextDocumentLayout *layout = document()->documentLayout();
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next()) {
      const int depth = depthOf(b);
      if (depth == 0) continue;
      const QRectF r = layout->blockBoundingRect(b).translated(-dx, -dy);
      if (r.bottom() < 0) continue;
      if (r.top() > viewport()->height()) break;
      for (int level = 0; level < depth; ++level) {
        const qreal x = margin + level * QuoteStep + 3;
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
      }
    }
  }

  // Ctrl+B and Ctrl+U where the main window's menu does not reach, as in a
  // dialog: there the keys come here.
  void keyPressEvent(QKeyEvent *e) override;

 private:
  bool sheet_;
  bool plain_once_ = false;
};

// The commands of Eudora's Edit > Text submenu and formatting toolbar.
enum Command {
  Bold, Italic, Underline, Color, Typewriter, Left, Center, Right,
  IndentIn, IndentOut, Bullets, Link, Rule, Clear,
  Plain, Strikeout, QuoteIn, QuoteOut, LastColor, Margins
};

// The colour last chosen with Color, for Last Text Color.
inline QColor &lastColor() {
  static QColor last(Qt::red);
  return last;
}

inline bool apply(Edit *e, Command what, QWidget *parent);

inline void Edit::keyPressEvent(QKeyEvent *e) {
  if (e->modifiers() == Qt::ControlModifier && (e->key() == Qt::Key_B || e->key() == Qt::Key_U)) {
    apply(this, e->key() == Qt::Key_B ? Bold : Underline, this);
    return;
  }
  QTextEdit::keyPressEvent(e);
}

// The blocks a cursor's selection touches, or its own.
inline QList<QTextBlock> touched(const QTextCursor &c) {
  QList<QTextBlock> blocks;
  const QTextDocument *doc = c.document();
  QTextBlock last = doc->findBlock(c.selectionEnd());
  for (QTextBlock b = doc->findBlock(c.selectionStart()); b.isValid(); b = b.next()) {
    blocks << b;
    if (b == last) break;
  }
  return blocks;
}

inline void setSize(Edit *e, int index) {
  QTextCharFormat f;
  const qreal points = sizes[qBound(0, index, 6)].points;
  f.setFontPointSize(points > 0 ? points : e->document()->defaultFont().pointSizeF());
  e->mergeCurrentCharFormat(f);
}

inline void setFamily(Edit *e, const QString &family) {
  QTextCharFormat f;
  f.setFontFamilies(QStringList{family});
  f.setFontFixedPitch(false);
  e->mergeCurrentCharFormat(f);
}

// False if the cursor is on the header lines, where styles have no place.
inline bool apply(Edit *e, Command what, QWidget *parent) {
  QTextCursor c = e->textCursor();
  if (e->inHeader(c)) return false;
  const QTextCharFormat now = c.charFormat();
  QTextCharFormat f;
  switch (what) {
    case Bold:
      f.setFontWeight(now.fontWeight() > QFont::Normal ? QFont::Normal : QFont::Bold);
      e->mergeCurrentCharFormat(f);
      break;
    case Italic:
      f.setFontItalic(!now.fontItalic());
      e->mergeCurrentCharFormat(f);
      break;
    case Underline:
      f.setFontUnderline(!now.fontUnderline());
      e->mergeCurrentCharFormat(f);
      break;
    case Color: {
      const QColor chosen = QColorDialog::getColor(
          now.hasProperty(QTextFormat::ForegroundBrush) ? now.foreground().color()
                                                         : QColor(Qt::black),
          parent, "Color");
      if (!chosen.isValid()) break;
      lastColor() = chosen;
      f.setForeground(chosen);
      e->mergeCurrentCharFormat(f);
      break;
    }
    case LastColor:
      f.setForeground(lastColor());
      e->mergeCurrentCharFormat(f);
      break;
    case Strikeout:
      f.setFontStrikeOut(!now.fontStrikeOut());
      e->mergeCurrentCharFormat(f);
      break;
    case Plain: {
      // The text's own styles go, its paragraphs stay as they are.
      if (c.hasSelection()) {
        c.setCharFormat(QTextCharFormat());
        e->setTextCursor(c);
      }
      e->setCurrentCharFormat(QTextCharFormat());
      break;
    }
    case QuoteIn:
    case QuoteOut:
      c.beginEditBlock();
      for (const QTextBlock &b : touched(c)) {
        QTextCursor one(b);
        setDepth(one, qMax(0, depthOf(b) + (what == QuoteIn ? 1 : -1)));
      }
      c.endEditBlock();
      break;
    case Margins:
      c.beginEditBlock();
      for (const QTextBlock &b : touched(c)) {
        QTextCursor one(b);
        QTextBlockFormat bf = one.blockFormat();
        bf.setIndent(0);
        bf.setAlignment(Qt::AlignLeft);
        one.setBlockFormat(bf);
      }
      c.endEditBlock();
      break;
    case Typewriter: {
      const bool on = !now.fontFixedPitch();
      f.setFontFixedPitch(on);
      f.setFontFamilies(QStringList{on ? fixedFamily() : e->document()->defaultFont().family()});
      e->mergeCurrentCharFormat(f);
      break;
    }
    case Left:
    case Center:
    case Right: {
      QTextBlockFormat b;
      b.setAlignment(what == Left ? Qt::AlignLeft : what == Center ? Qt::AlignHCenter
                                                                     : Qt::AlignRight);
      c.mergeBlockFormat(b);
      break;
    }
    case IndentIn:
    case IndentOut:
      c.beginEditBlock();
      for (const QTextBlock &b : touched(c)) {
        QTextCursor one(b);
        QTextBlockFormat bf = one.blockFormat();
        bf.setIndent(qMax(0, bf.indent() + (what == IndentIn ? 1 : -1)));
        one.setBlockFormat(bf);
      }
      c.endEditBlock();
      break;
    case Bullets:
      c.beginEditBlock();
      if (QTextList *list = c.currentList()) {
        for (const QTextBlock &b : touched(c)) {
          if (b.textList() != list) continue;
          list->remove(b);
          QTextCursor one(b);
          QTextBlockFormat bf = one.blockFormat();
          bf.setIndent(0);
          one.setBlockFormat(bf);
        }
      } else {
        QTextListFormat lf;
        lf.setStyle(QTextListFormat::ListDisc);
        c.createList(lf);
      }
      c.endEditBlock();
      break;
    case Link: {
      bool ok = false;
      const QString url = QInputDialog::getText(parent, "Make Hyperlink",
                                                "Address (https://, http:// or mailto:):",
                                                QLineEdit::Normal, "https://", &ok)
                              .trimmed();
      if (!ok || url.isEmpty()) break;
      if (!safeHref(url)) {
        QMessageBox::warning(parent, "Make Hyperlink",
                             "A link goes to an https://, http:// or mailto: address.");
        break;
      }
      f.setAnchor(true);
      f.setAnchorHref(url);
      f.setForeground(QColor(0, 0, 238));
      f.setFontUnderline(true);
      if (c.hasSelection()) {
        c.mergeCharFormat(f);
      } else {
        const QTextCharFormat before = c.charFormat();
        c.insertText(url, f);
        c.setCharFormat(before);
        e->setCurrentCharFormat(before);
      }
      break;
    }
    case Rule: {
      c.beginEditBlock();
      const int depth = depthOf(c.block());
      c.insertBlock();
      QTextBlockFormat rule;
      rule.setProperty(QTextFormat::BlockTrailingHorizontalRulerWidth,
                       QTextLength(QTextLength::PercentageLength, 100));
      c.setBlockFormat(rule);
      setDepth(c, depth);
      c.insertBlock(QTextBlockFormat());
      setDepth(c, depth);
      c.endEditBlock();
      e->setTextCursor(c);
      break;
    }
    case Clear: {
      if (!c.hasSelection()) {
        const QTextBlock start = bodyStart(e->document(), e->sheet());
        if (!start.isValid()) break;
        c.setPosition(start.position());
        c.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
      }
      c.beginEditBlock();
      c.setCharFormat(QTextCharFormat());
      for (const QTextBlock &b : touched(c)) {
        if (QTextList *list = b.textList()) list->remove(b);
        QTextCursor one(b);
        const int depth = depthOf(b);
        one.setBlockFormat(QTextBlockFormat());
        setDepth(one, depth);
      }
      c.endEditBlock();
      e->setCurrentCharFormat(QTextCharFormat());
      break;
    }
  }
  e->setFocus();
  return true;
}

// The formatting toolbar above a styled text.
inline QWidget *formatBar(Edit *e, QWidget *parent_window) {
  auto *bar = new QWidget;
  auto *row = new QHBoxLayout(bar);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(2);
  auto *family = new QFontComboBox;
  family->setFocusPolicy(Qt::NoFocus);
  family->setMaximumWidth(180);
  family->setCurrentFont(e->document()->defaultFont());
  row->addWidget(family);
  auto *size = new QComboBox;
  size->setFocusPolicy(Qt::NoFocus);
  for (const Size &s : sizes) size->addItem(s.name);
  size->setCurrentIndex(1);
  row->addWidget(size);
  QObject::connect(family, &QFontComboBox::textActivated, e,
                   [e](const QString &name) { setFamily(e, name); e->setFocus(); });
  QObject::connect(size, QOverload<int>::of(&QComboBox::activated), e,
                   [e](int index) { setSize(e, index); e->setFocus(); });
  struct Button {
    Command command;
    const char *icon, *text, *tip;
  };
  const Button buttons[] = {
      {Bold, "format-text-bold", "B", "Bold"},
      {Italic, "format-text-italic", "I", "Italic"},
      {Underline, "format-text-underline", "U", "Underline"},
      {Color, "format-text-color", "Color", "Color"},
      {Typewriter, "", "Tt", "Typewriter"},
      {Left, "format-justify-left", "Left", "Left"},
      {Center, "format-justify-center", "Center", "Center"},
      {Right, "format-justify-right", "Right", "Right"},
      {IndentOut, "format-indent-less", "<<", "Indent Out"},
      {IndentIn, "format-indent-more", ">>", "Indent In"},
      {Bullets, "format-list-unordered", "List", "Bulleted List"},
      {Link, "insert-link", "Link", "Make Hyperlink"},
      {Rule, "", "Line", "Horizontal Line"},
      {Clear, "edit-clear", "Clear", "Clear Formatting"},
  };
  QHash<int, QToolButton *> made;
  for (const Button &b : buttons) {
    auto *button = new QToolButton;
    button->setFocusPolicy(Qt::NoFocus);
    button->setAutoRaise(true);
    button->setToolTip(b.tip);
    const QIcon icon = *b.icon ? QIcon::fromTheme(b.icon) : QIcon();
    if (!icon.isNull()) button->setIcon(icon);
    else button->setText(b.text);
    if (b.command == Bold || b.command == Italic || b.command == Underline ||
        b.command == Typewriter)
      button->setCheckable(true);
    const Command command = b.command;
    QObject::connect(button, &QToolButton::clicked, e, [e, command, parent_window] {
      apply(e, command, parent_window);
    });
    row->addWidget(button);
    made[command] = button;
  }
  row->addStretch();
  // The buttons show the styles where the cursor is.
  QObject::connect(e, &QTextEdit::currentCharFormatChanged, bar,
                   [made, family, size, e](const QTextCharFormat &f) {
    made[Bold]->setChecked(f.fontWeight() > QFont::Normal);
    made[Italic]->setChecked(f.fontItalic());
    made[Underline]->setChecked(f.fontUnderline());
    made[Typewriter]->setChecked(f.fontFixedPitch());
    const QStringList families = f.fontFamilies().toStringList();
    const QSignalBlocker quiet(family);
    family->setCurrentFont(QFont(families.isEmpty() ? e->document()->defaultFont().family()
                                                    : families.first()));
    int index = 1;
    if (f.hasProperty(QTextFormat::FontPointSize))
      for (int i = 0; i < 7; ++i)
        if (sizes[i].points > 0 && qAbs(sizes[i].points - f.fontPointSize()) < 0.5) index = i;
    size->setCurrentIndex(index);
  });
  return bar;
}

}  // namespace styled

#endif
