// The preview pane follows the theme, and stays readable under any.
#include "themed_text.h"
#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
      ++failures;                                                     \
    }                                                                 \
  } while (0)

static QString page(ThemedText &t) {
  for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();
  return t.viewport()->grab().toImage().pixelColor(150, 60).name();
}
static QString ink(ThemedText &t) {
  return t.palette().color(QPalette::Text).name();
}
static void colours(const char *base, const char *text) {
  QPalette p;
  p.setColor(QPalette::Base, QColor(base));
  p.setColor(QPalette::Text, QColor(text));
  QApplication::setPalette(p);
}

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QApplication::setStyle("Fusion");
  colours("#ffffff", "#000000");
  ThemedText t;
  t.setReadOnly(true);
  t.resize(200, 100);
  t.show();
  CHECK(page(t) == "#ffffff" && ink(t) == "#000000");

  // A dark style, chosen while the pane is open, and an unreadable one.
  colours("#202020", "#dddddd");
  CHECK(page(t) == "#202020" && ink(t) == "#dddddd");
  colours("#202020", "#000000");
  CHECK(page(t) == "#ffffff" && ink(t) == "#000000");
  colours("#202020", "#dddddd");
  CHECK(page(t) == "#202020" && ink(t) == "#dddddd");
  colours("#ffffff", "#000000");
  CHECK(page(t) == "#ffffff");

  // Style sheets: a dark one, one that leaves the text dark, dark again, none.
  app.setStyleSheet("QWidget { background: #222222; color: #eeeeee; }");
  CHECK(page(t) == "#222222" && ink(t) == "#eeeeee");
  app.setStyleSheet("QWidget { background: #222222; }");
  CHECK(page(t) == "#ffffff" && ink(t) == "#000000");
  app.setStyleSheet("QWidget { background: #222222; color: #eeeeee; }");
  CHECK(page(t) == "#222222" && ink(t) == "#eeeeee");
  app.setStyleSheet(QString());
  CHECK(page(t) == "#ffffff" && ink(t) == "#000000");

  if (failures == 0) std::printf("themed_text_test: all passed\n");
  return failures != 0;
}
