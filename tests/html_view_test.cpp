// The choosing and copying of text in an HTML message (html_view.h), run by
// make check without a screen (QT_QPA_PLATFORM=offscreen).
#include <QApplication>
#include <cstdio>

#include "html_view.h"

static int failures = 0;

#define CHECK(cond)                                                           \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                             \
    }                                                                         \
  } while (0)

static void mouse(HtmlView &v, QEvent::Type type, QPointF at, Qt::MouseButtons held) {
  QMouseEvent e(type, at, v.mapToGlobal(at), Qt::LeftButton, held, Qt::NoModifier);
  QApplication::sendEvent(&v, &e);
}

static void select_all_takes_every_line() {
  HtmlView v("<p>First line</p><p>Second <b>bold</b> line</p>");
  v.resize(400, 200);
  v.show();
  CHECK(!v.hasSelection());
  v.selectAll();
  CHECK(v.selectedText() == "First line\nSecond bold line");
}

static void a_drag_chooses_from_the_press_to_the_release() {
  HtmlView v("<p style='font-size:20px'>alpha beta gamma</p>");
  v.resize(400, 100);
  v.show();
  v.selectAll();
  const QString all = v.selectedText();
  CHECK(all == "alpha beta gamma");
  // Press at the far left of the line, release far to the right of it.
  mouse(v, QEvent::MouseButtonPress, QPointF(1, 30), Qt::LeftButton);
  mouse(v, QEvent::MouseMove, QPointF(399, 30), Qt::LeftButton);
  mouse(v, QEvent::MouseButtonRelease, QPointF(399, 30), Qt::NoButton);
  CHECK(v.selectedText() == "alpha beta gamma");
  // A click alone chooses nothing.
  mouse(v, QEvent::MouseButtonPress, QPointF(20, 30), Qt::LeftButton);
  mouse(v, QEvent::MouseButtonRelease, QPointF(20, 30), Qt::NoButton);
  CHECK(!v.hasSelection());
}

static void copy_puts_it_on_the_clipboard() {
  HtmlView v("<div>copy me</div>");
  v.resize(300, 100);
  v.show();
  v.selectAll();
  v.copy();
  CHECK(QGuiApplication::clipboard()->text() == "copy me");
}

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  select_all_takes_every_line();
  a_drag_chooses_from_the_press_to_the_release();
  copy_puts_it_on_the_clipboard();
  if (failures) std::fprintf(stderr, "html_view_test: %d failed\n", failures);
  else std::printf("html_view_test: all passed\n");
  return failures ? 1 : 0;
}
