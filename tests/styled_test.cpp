// The tests of the Edit > Text commands of styled_edit.h, run by make check
// without a screen (QT_QPA_PLATFORM=offscreen).
#include <QApplication>
#include <cstdio>

#include "styled_edit.h"

static int failures = 0;

#define CHECK(cond)                                                           \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                             \
    }                                                                         \
  } while (0)

// A body (not a sheet) with one line, all of it chosen.
static void choose_all(styled::Edit &e, const QString &text) {
  e.setPlainText(text);
  QTextCursor c(e.document());
  c.select(QTextCursor::Document);
  e.setTextCursor(c);
}

static void strikeout_goes_out_as_s() {
  styled::Edit e(false);
  choose_all(e, "gone");
  CHECK(styled::apply(&e, styled::Strikeout, nullptr));
  CHECK(styled::htmlBody(e.document(), false, e.document()->defaultFont()).contains("<s>gone</s>"));
  CHECK(styled::isStyled(e.document(), false, e.document()->defaultFont()));
}

static void quote_levels_add_and_remove() {
  styled::Edit e(false);
  choose_all(e, "said");
  styled::apply(&e, styled::QuoteIn, nullptr);
  styled::apply(&e, styled::QuoteIn, nullptr);
  CHECK(styled::plainBody(e.document(), false) == "> > said\n");
  styled::apply(&e, styled::QuoteOut, nullptr);
  CHECK(styled::plainBody(e.document(), false) == "> said\n");
  styled::apply(&e, styled::QuoteOut, nullptr);
  styled::apply(&e, styled::QuoteOut, nullptr);  // never below none
  CHECK(styled::plainBody(e.document(), false) == "said\n");
}

static void plain_takes_the_styles_away() {
  styled::Edit e(false);
  choose_all(e, "loud");
  styled::apply(&e, styled::Bold, nullptr);
  styled::apply(&e, styled::Italic, nullptr);
  CHECK(styled::isStyled(e.document(), false, e.document()->defaultFont()));
  styled::apply(&e, styled::Plain, nullptr);
  CHECK(!styled::isStyled(e.document(), false, e.document()->defaultFont()));
}

static void margins_normal_resets_indent_and_alignment() {
  styled::Edit e(false);
  choose_all(e, "moved");
  styled::apply(&e, styled::IndentIn, nullptr);
  styled::apply(&e, styled::Right, nullptr);
  styled::apply(&e, styled::Margins, nullptr);
  const QTextBlockFormat f = e.document()->begin().blockFormat();
  CHECK(f.indent() == 0 && (f.alignment() & Qt::AlignLeft));
}

static void last_color_is_the_one_chosen() {
  styled::Edit e(false);
  choose_all(e, "red");
  styled::lastColor() = QColor(10, 120, 30);
  styled::apply(&e, styled::LastColor, nullptr);
  CHECK(styled::htmlBody(e.document(), false, e.document()->defaultFont()).contains("#0a781e"));
}

static void styles_stay_off_the_header() {
  styled::Edit e(true);
  e.setPlainText("To: bob\nSubject: x\n\nbody");
  QTextCursor c(e.document());
  e.setTextCursor(c);  // on the To: line
  CHECK(!styled::apply(&e, styled::Strikeout, nullptr));
}

int main(int argc, char **argv) {
  QApplication application(argc, argv);
  strikeout_goes_out_as_s();
  quote_levels_add_and_remove();
  plain_takes_the_styles_away();
  margins_normal_resets_indent_and_alignment();
  last_color_is_the_one_chosen();
  styles_stay_off_the_header();
  std::printf("styled_test: %s\n", failures == 0 ? "6 passed" : "FAILED");
  return failures > 0 ? 1 : 0;
}
