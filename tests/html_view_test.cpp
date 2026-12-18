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

static void tracking_pixel_shape() {
  const QString ok = "https://example.com/x.gif";
  CHECK(HtmlView::isTrackingImage(ok, "1", "1", "", ""));
  CHECK(HtmlView::isTrackingImage(ok, "0", "0", "", ""));
  CHECK(HtmlView::isTrackingImage(ok, "1px", "1px", "", ""));
  CHECK(HtmlView::isTrackingImage(ok, "5", "5", "", ""));
  CHECK(HtmlView::isTrackingImage(ok, "0", "2", "", ""));
  CHECK(HtmlView::isTrackingImage(ok, "", "", "max-width:1px", ""));
  CHECK(HtmlView::isTrackingImage(ok, "", "", "max-height:1px", ""));
  CHECK(HtmlView::isTrackingImage(ok, "", "", "", "cloudmagic-smart-beacon"));
  CHECK(HtmlView::isTrackingImage(
      "https://www.google-analytics.com/pixel.png", "", "", "", ""));
  CHECK(HtmlView::isTrackingImage(
      "https://sub.google-analytics.com/pixel.png", "", "", "", ""));

  CHECK(!HtmlView::isTrackingImage(ok, "2", "13", "", ""));
  CHECK(!HtmlView::isTrackingImage(ok, "", "", "max-width:2px", ""));
  CHECK(!HtmlView::isTrackingImage(ok, "", "", "max-height:2px", ""));
  CHECK(!HtmlView::isTrackingImage(
      "https://notgoogle-analytics.com/pixel.png", "", "", "", ""));
  CHECK(!HtmlView::isTrackingImage(ok, "600", "400", "", ""));
  CHECK(!HtmlView::isTrackingImage(ok, "1", "", "", ""));
  CHECK(!HtmlView::isTrackingImage("images/pixel.gif", "1", "1", "", ""));
}

static void tracking_pixels_are_listed_apart() {
  HtmlView v(
      "<img src='https://example.com/photo.png' width='600' height='400'>"
      "<img src='https://www.google-analytics.com/pixel.png' width='1' height='1'>"
      "<img src='https://example.com/tiny.gif' width='1' height='1'>"
      "<img src='https://example.com/photo.png'>"
      "<img src='cid:abc'>");
  v.resize(400, 200);
  v.heightForWidthDone(400);
  CHECK(v.remote() == QStringList{"https://example.com/photo.png"});
  CHECK(v.trackers() ==
        (QStringList{"https://www.google-analytics.com/pixel.png",
                     "https://example.com/tiny.gif"}));
}

static void tracker_limit_and_dedup() {
  QString html;
  for (int i = 0; i < 30; ++i)
    html += QString("<img src='https://example.com/n%1.png' width='100' height='100'>")
                .arg(i);
  for (int i = 0; i < 30; ++i)
    html += QString("<img src='https://example.com/t%1.gif' width='1' height='1'>").arg(i);
  HtmlView v(html.toUtf8());
  v.resize(400, 200);
  v.heightForWidthDone(400);
  CHECK(v.remote().size() == 30);
  CHECK(v.trackers().size() == 20);
  CHECK(v.remote().size() + v.trackers().size() == 50);

  HtmlView m(
      "<img src='https://example.com/mixed.gif' width='1' height='1'>"
      "<img src='https://example.com/mixed.gif' width='600' height='400'>");
  m.resize(400, 200);
  m.heightForWidthDone(400);
  CHECK(m.remote().isEmpty());
  CHECK(m.trackers() == QStringList{"https://example.com/mixed.gif"});
}

static void css_background_stays_an_ordinary_image() {
  HtmlView v(
      "<div style=\"background-image:url('https://example.com/bg.png');"
      " height:20px\">x</div>");
  v.resize(400, 200);
  v.heightForWidthDone(400);
  CHECK(v.remote().contains("https://example.com/bg.png"));
  CHECK(!v.trackers().contains("https://example.com/bg.png"));
}

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  select_all_takes_every_line();
  a_drag_chooses_from_the_press_to_the_release();
  copy_puts_it_on_the_clipboard();
  tracking_pixel_shape();
  tracking_pixels_are_listed_apart();
  tracker_limit_and_dedup();
  css_background_stays_an_ordinary_image();
  if (failures) std::fprintf(stderr, "html_view_test: %d failed\n", failures);
  else std::printf("html_view_test: all passed\n");
  return failures ? 1 : 0;
}
