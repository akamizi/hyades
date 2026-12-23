// The preview pane's text: in the colours of the style and style sheet in
// use, unless those cannot be read, a sheet that darkens the page and leaves
// the text dark: then black on white.

#ifndef THEMED_TEXT_H
#define THEMED_TEXT_H

#include <QtWidgets>
#include <algorithm>
#include <cmath>

// Black on white whatever the style or style sheet. A widget's own sheet wins
// over the application's.
inline void readable(QPlainTextEdit *text) {
  text->setStyleSheet(
      "QPlainTextEdit { background: #ffffff; color: #000000;"
      " selection-background-color: #3874d8; selection-color: #ffffff; }");
}

class ThemedText : public QPlainTextEdit {
 public:
  explicit ThemedText(QWidget *parent = nullptr) : QPlainTextEdit(parent) {
    later();
  }

  // WCAG's contrast ratio, from 1 (the same colour) to 21 (black on white).
  static double contrast(const QColor &a, const QColor &b) {
    const double x = luminance(a), y = luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
  }

 protected:
  // The application's palette is asked for too: a pane that went back to black
  // on white has its own colours, and hears of no other change.
  bool event(QEvent *event) override {
    const QEvent::Type type = event->type();
    const bool done = QPlainTextEdit::event(event);
    if (type == QEvent::StyleChange || type == QEvent::PaletteChange ||
        type == QEvent::ApplicationPaletteChange)
      later();
    return done;
  }

 private:
  static double luminance(const QColor &c) {
    const auto linear = [](double v) {
      return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) +
           0.0722 * linear(c.blueF());
  }

  // Once the change has reached every widget; our own sheet changes the style
  // too, and must not ask again.
  void later() {
    if (busy_ || waiting_) return;
    waiting_ = true;
    QTimer::singleShot(0, this, [this] {
      waiting_ = false;
      busy_ = true;
      if (!styleSheet().isEmpty()) setStyleSheet(QString());
      ensurePolished();
      // With a sheet in use Qt puts the sheet's colours in the palette.
      if (contrast(palette().color(QPalette::Base),
                   palette().color(QPalette::Text)) < 4.5)
        readable(this);
      busy_ = false;
    });
  }

  bool waiting_ = false, busy_ = false;
};

#endif
