// The tests of wazoo.h, run by make check without a screen
// (QT_QPA_PLATFORM=offscreen). Each test makes its own main window.
#include <QApplication>
#include <QDockWidget>
#include <QLineEdit>
#include <QMainWindow>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QStatusBar>
#include <QTabBar>
#include <QTemporaryDir>
#include <cstdio>
#include <functional>
#include <vector>

#include "wazoo.h"

using wazoo::Mode;

static int failures = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,       \
                   __LINE__, #cond);                                    \
      ++failures;                                                       \
    }                                                                   \
  } while (0)

static void settle() {
  QApplication::processEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QApplication::processEvents();
}

// A main window with an MDI area in the middle, as Hyades's.
struct Fixture {
  QMainWindow *window = new QMainWindow;
  QMdiArea *mdi = new QMdiArea;
  wazoo::Host host{*window, *mdi};
  Fixture() {
    window->setCentralWidget(mdi);
    window->statusBar();
    window->resize(1000, 700);
    window->show();
    settle();
  }
  ~Fixture() { delete window; }
};

// Settings in a file of their own, as Hyades's are in QSettings.
struct Ini {
  QTemporaryDir dir;
  QSettings settings{dir.filePath("wazoo.ini"), QSettings::IniFormat};
};

static QStringList tabTexts(QTabWidget *tabs) {
  QStringList out;
  if (tabs)
    for (int i = 0; i < tabs->count(); ++i) out << tabs->tabText(i);
  return out;
}

static QPoint tabCenter(QTabWidget *tabs, int index) {
  QTabBar *bar = tabs->tabBar();
  return bar->mapToGlobal(bar->tabRect(index).center());
}

// The texts of a menu's actions, its submenus' too, without separators.
static QStringList texts(const QMenu &menu) {
  QStringList out;
  for (QAction *a : menu.actions()) {
    if (a->isSeparator()) continue;
    if (a->menu()) out << texts(*a->menu());
    else out << a->text();
  }
  return out;
}

static QAction *action(const QMenu &menu, const QString &text) {
  for (QAction *a : menu.actions()) {
    if (a->menu()) {
      if (QAction *inner = action(*a->menu(), text)) return inner;
    } else if (a->text() == text) {
      return a;
    }
  }
  return nullptr;
}

// --- groups ---------------------------------------------------------------

static void group_tabs_its_tools() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  settle();
  CHECK(f.host.groupOf("a") == g && f.host.groupOf("b") == g);
  CHECK(f.host.tabs("a") && f.host.tabs("a") == f.host.tabs("b"));
  CHECK(tabTexts(f.host.tabs("a")) == QStringList({"A", "B"}));
  CHECK(f.host.tabs("a")->tabPosition() == QTabWidget::South);
  CHECK(f.window->dockWidgetArea(f.host.dock("a")) == Qt::LeftDockWidgetArea);
  CHECK(f.host.dock("a")->objectName() == QString("wazoo-group-%1").arg(g));
  CHECK(f.host.dock("a")->windowTitle() == "A");
  CHECK(f.host.shown("a") && f.host.shown("b"));  // the group is what shows
  CHECK(f.host.dock("a")->isVisible());
}

static void groups_stack_not_tab() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("b", "B", new QWidget, g2);
  f.host.show("a");
  f.host.show("b");
  settle();
  CHECK(f.host.dock("a") != f.host.dock("b"));
  CHECK(f.window->dockWidgetArea(f.host.dock("b")) == Qt::LeftDockWidgetArea);
  CHECK(f.window->tabifiedDockWidgets(f.host.dock("a")).isEmpty());
  CHECK(!(f.window->dockOptions() & QMainWindow::AllowTabbedDocks));
}

static void group_home_side_and_tab_location() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked, Qt::BottomDockWidgetArea, QSize(640, 420),
                                QTabWidget::West);
  f.host.add("t", "T", new QWidget, g);
  f.host.show("t");
  settle();
  CHECK(f.window->dockWidgetArea(f.host.dock("t")) == Qt::BottomDockWidgetArea);
  CHECK(f.host.tabs("t")->tabPosition() == QTabWidget::West);
}

static void mdi_group_holds_tabs() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Mdi);
  auto *a = new QWidget, *b = new QWidget;
  f.host.add("a", "A", a, g);
  f.host.add("b", "B", b, g);
  CHECK(f.mdi->subWindowList().isEmpty());  // made when first shown
  f.host.show("a");
  settle();
  CHECK(f.mdi->subWindowList().size() == 1);
  QMdiSubWindow *sub = f.host.sub("a");
  CHECK(sub && sub == f.host.sub("b") && sub->isAncestorOf(a) && sub->isAncestorOf(b));
  CHECK(sub && sub->size() == QSize(640, 420) && sub->windowTitle() == "A");
  CHECK(f.host.dock("a")->isHidden());
}

static void mode_moves_the_whole_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Mdi);
  auto *a = new QWidget;
  auto *edit = new QLineEdit(a);
  QPointer<QWidget> a_ptr(a);
  QPointer<QLineEdit> edit_ptr(edit);
  f.host.add("a", "A", a, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  settle();
  f.host.setMode("b", Mode::Docked);
  settle();
  CHECK(f.host.mode("a") == Mode::Docked && f.host.mode("b") == Mode::Docked);
  CHECK(f.host.dock("a")->isAncestorOf(a) && f.host.dock("a")->isVisible());
  CHECK(!f.host.sub("a"));
  CHECK(f.mdi->subWindowList().isEmpty() || f.mdi->subWindowList().first()->isHidden());
  f.host.setMode("a", Mode::Floating);
  settle();
  CHECK(f.host.dock("a")->isFloating() && f.host.mode("b") == Mode::Floating);
  f.host.setMode("a", Mode::Mdi);
  settle();
  CHECK(a_ptr && edit_ptr && edit_ptr->parent() == a);
  CHECK(f.host.sub("a") && f.host.sub("a")->isAncestorOf(a) && f.host.sub("a")->isVisible());
  CHECK(f.host.dock("a")->isHidden());
}

static void close_hides_the_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Mdi);
  auto *a = new QWidget, *b = new QWidget;
  QPointer<QWidget> a_ptr(a);
  f.host.add("a", "A", a, g);
  f.host.add("b", "B", b, g);
  f.host.show("a");
  settle();
  f.host.sub("a")->close();
  settle();
  CHECK(a_ptr && !f.host.shown("a") && !f.host.shown("b"));
  f.host.show("b");
  settle();
  CHECK(f.host.shown("a") && f.host.sub("b")->isVisible() && b->isVisible());
  CHECK(f.host.tabs("b")->currentWidget() == b && f.host.sub("b")->windowTitle() == "B");
  CHECK(f.mdi->activeSubWindow() == f.host.sub("b"));
}

static void hide_hides_the_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  f.host.hide("b");
  settle();
  CHECK(!f.host.shown("a") && f.host.dock("a")->isHidden());
}

static void close_of_dock_hides_the_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.show("a");
  settle();
  f.host.dock("a")->close();
  settle();
  CHECK(!f.host.shown("a"));
}

static void show_brings_its_tab_front() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  auto *a = new QWidget, *b = new QWidget;
  f.host.add("a", "A", a, g);
  f.host.add("b", "B", b, g);
  f.host.show("a");
  f.host.show("b");
  settle();
  CHECK(f.host.tabs("a")->currentWidget() == b && f.host.dock("a")->windowTitle() == "B");
  CHECK(b->isVisible() && !a->isVisible());
}

// The caller is told when a tool comes in front, to read what it shows.
static void showing_tells_the_tool_in_front() {
  Fixture f;
  QStringList seen;
  f.host.showing = [&](const QString &key, bool opened) {
    seen << key + (opened ? "+" : "");
  };
  const int g = f.host.addGroup(Mode::Mdi);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  f.host.tabs("a")->setCurrentIndex(1);
  f.host.show("a");
  f.host.hide("a");
  f.host.show("b");
  CHECK(seen == QStringList({"a+", "b", "a", "b+"}));
}

static void panel_menu_on_mdi_group_shows_its_window() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  auto *page = new QWidget;
  f.host.add("t", "T", page, g);
  f.host.show("t");
  settle();
  f.host.setMode("t", Mode::Mdi);
  f.host.hide("t");
  settle();
  f.host.dock("t")->toggleViewAction()->trigger();
  settle();
  CHECK(f.host.mode("t") == Mode::Mdi && f.host.shown("t"));
  CHECK(f.host.dock("t")->isHidden());
  CHECK(f.host.sub("t") && f.host.sub("t")->isVisible() && page->isVisible());
}

// Where a floating dock cannot be dragged back (Wayland), showing it docks it.
static void show_docks_floating_when_asked() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Floating);
  auto *page = new QWidget;
  f.host.add("t", "T", page, g);
  f.host.show("t");
  settle();
  CHECK(f.host.mode("t") == Mode::Floating && f.host.dock("t")->isFloating());
  f.host.dock_floating_on_show = true;
  f.host.show("t");
  settle();
  CHECK(f.host.mode("t") == Mode::Docked && !f.host.dock("t")->isFloating());
  CHECK(f.host.dock("t")->isVisible() && page->isVisible());
}

static void sub_created_once_per_group() {
  Fixture f;
  QStringList names;
  QMdiSubWindow *last = nullptr;
  f.host.sub_created = [&](const QString &name, QMdiSubWindow *sub) {
    names << name;
    last = sub;
  };
  const int g = f.host.addGroup(Mode::Mdi);
  f.host.add("t", "T", new QWidget, g);
  f.host.show("t");
  f.host.hide("t");
  f.host.show("t");
  f.host.setMode("t", Mode::Docked);
  f.host.setMode("t", Mode::Mdi);
  settle();
  CHECK(names == QStringList({QString("window-%1").arg(g)}) && last == f.host.sub("t"));
}

static void is_active_follows_focus() {
  Fixture f;
  auto *page = new QWidget;
  auto *edit = new QLineEdit(page);
  f.host.add("a", "A", page, f.host.addGroup(Mode::Docked));
  auto *other = new QLineEdit;
  const int g = f.host.addGroup(Mode::Mdi);
  f.host.add("t", "T", other, g);
  f.host.add("u", "U", new QLineEdit, g);
  f.host.show("a");
  f.host.show("t");
  settle();
  f.window->activateWindow();
  edit->setFocus();
  settle();
  CHECK(f.host.isActive("a") && !f.host.isActive("t"));
  other->setFocus();  // as a click in it
  settle();
  CHECK(f.host.isActive("t") && !f.host.isActive("a") && !f.host.isActive("u"));
}

// --- moving tools between groups ------------------------------------------

static void move_to_other_group() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Mdi);
  auto *b = new QWidget;
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("b", "B", b, g1);
  f.host.add("c", "C", new QWidget, g2);
  f.host.show("b");
  settle();
  CHECK(f.host.moveTo("b", g2, 0));
  settle();
  CHECK(f.host.groupOf("b") == g2 && tabTexts(f.host.tabs("c")) == QStringList({"B", "C"}));
  CHECK(tabTexts(f.host.tabs("a")) == QStringList({"A"}));
  CHECK(f.host.shown("b") && f.host.tabs("b")->currentWidget() == b && b->isVisible());
  CHECK(f.host.sub("b") && f.host.sub("b")->isAncestorOf(b));
}

static void moving_the_last_tool_removes_its_group() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("b", "B", new QWidget, g2);
  QPointer<QDockWidget> old = f.host.dock("b");
  f.host.show("a");
  f.host.show("b");
  settle();
  CHECK(f.host.moveTo("b", g1));
  settle();
  CHECK(f.host.groups() == QList<int>({g1}) && !old);
  CHECK(tabTexts(f.host.tabs("a")) == QStringList({"A", "B"}));
}

static void new_group_from_a_tool() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  auto *b = new QWidget;
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", b, g);
  f.host.show("a");
  settle();
  const int n = f.host.newGroup("b", Mode::Mdi, QPoint(30, 40));
  settle();
  CHECK(n >= 0 && n != g && f.host.groupOf("b") == n && f.host.mode("b") == Mode::Mdi);
  CHECK(f.host.mode("a") == Mode::Docked && f.host.groups().size() == 2);
  CHECK(f.host.sub("b") && f.host.sub("b")->isVisible() && f.host.sub("b")->pos() == QPoint(30, 40));
  CHECK(b->isVisible());
}

static void drop_on_a_tab_joins_its_group() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Docked, Qt::RightDockWidgetArea);
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("x", "X", new QWidget, g1);
  f.host.add("b", "B", new QWidget, g2);
  f.host.add("c", "C", new QWidget, g2);
  f.host.show("a");
  f.host.show("b");
  settle();
  QTabWidget *target = f.host.tabs("b");
  CHECK(f.host.dropAt("a", target->tabBar(), tabCenter(target, 1)));
  settle();
  CHECK(tabTexts(f.host.tabs("b")) == QStringList({"B", "A", "C"}));
}

static void drop_on_a_group_page_appends() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Docked, Qt::RightDockWidgetArea);
  auto *b = new QWidget;
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("x", "X", new QWidget, g1);
  f.host.add("b", "B", b, g2);
  f.host.show("a");
  f.host.show("b");
  settle();
  CHECK(f.host.dropAt("a", b, b->mapToGlobal(b->rect().center())));
  CHECK(tabTexts(f.host.tabs("b")) == QStringList({"B", "A"}));
}

static void drop_in_its_own_bar_reorders() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.add("c", "C", new QWidget, g);
  f.host.show("a");
  settle();
  QTabWidget *tabs = f.host.tabs("a");
  CHECK(f.host.dropAt("a", tabs->tabBar(), tabCenter(tabs, 2)));
  CHECK(tabTexts(tabs) == QStringList({"B", "C", "A"}) && f.host.groups().size() == 1);
}

static void drop_on_blank_mdi_area_makes_a_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  settle();
  QWidget *blank = f.mdi->viewport();
  CHECK(f.host.dropAt("b", blank, blank->mapToGlobal(QPoint(50, 60))));
  settle();
  CHECK(f.host.groupOf("b") != g && f.host.mode("b") == Mode::Mdi);
  CHECK(f.host.sub("b") && f.host.sub("b")->pos() == QPoint(50, 60) && f.host.sub("b")->isVisible());
}

static void drop_on_status_bar_makes_a_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  settle();
  QStatusBar *bar = f.window->statusBar();
  CHECK(f.host.dropAt("b", bar, bar->mapToGlobal(bar->rect().center())));
  CHECK(f.host.groupOf("b") != g && f.host.mode("b") == Mode::Mdi && f.host.shown("b"));
}

static void drop_on_another_window_does_nothing() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  auto *mailbox = new QWidget;
  f.mdi->addSubWindow(mailbox)->show();
  settle();
  CHECK(!f.host.dropAt("b", mailbox, mailbox->mapToGlobal(QPoint(5, 5))));
  CHECK(f.host.groupOf("b") == g && f.host.groups().size() == 1);
}

// The mouse: press on a tab, move away, let go over another group's tab.
static void drag_a_tab_with_the_mouse() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Docked, Qt::RightDockWidgetArea);
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("x", "X", new QWidget, g1);
  f.host.add("b", "B", new QWidget, g2);
  f.host.show("a");
  f.host.show("b");
  settle();
  QTabBar *from = f.host.tabs("a")->tabBar();
  const QPoint start = from->tabRect(0).center();
  const QPoint end = tabCenter(f.host.tabs("b"), 0);
  QMouseEvent press(QEvent::MouseButtonPress, start, from->mapToGlobal(start), Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(from, &press);
  const QPoint far = from->mapFromGlobal(end);
  QMouseEvent move(QEvent::MouseMove, far, end, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(from, &move);
  QMouseEvent release(QEvent::MouseButtonRelease, far, end, Qt::LeftButton, Qt::NoButton,
                      Qt::NoModifier);
  QApplication::sendEvent(from, &release);
  settle();
  CHECK(f.host.groupOf("a") == g2 && tabTexts(f.host.tabs("b")) == QStringList({"A", "B"}));
}

// --- menus ----------------------------------------------------------------

static void menu_lists_eudoras_items() {
  Fixture f;
  f.host.add("t", "T", new QWidget, f.host.addGroup(Mode::Docked));
  QMenu m;
  f.host.fillMenu(&m, "t");
  CHECK(texts(m) == QStringList({"Docked", "Floating", "MDI Child", "Hide", "Top", "Bottom",
                                 "Left", "Right", "Show Single Tab"}));
  CHECK(action(m, "Docked")->isChecked() && action(m, "Bottom")->isChecked());
  CHECK(action(m, "Show Single Tab")->isChecked());
}

static void menu_actions_act_on_the_group() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  settle();
  {
    QMenu m;
    f.host.fillMenu(&m, "b");
    action(m, "Floating")->trigger();
  }
  settle();
  CHECK(f.host.mode("a") == Mode::Floating && f.host.dock("a")->isFloating());
  {
    QMenu m;
    f.host.fillMenu(&m, "b");
    action(m, "Top")->trigger();
  }
  CHECK(f.host.tabs("a")->tabPosition() == QTabWidget::North);
  {
    QMenu m;
    f.host.fillMenu(&m, "a");
    action(m, "Hide")->trigger();
  }
  CHECK(!f.host.shown("a") && !f.host.shown("b"));
}

static void tab_location_per_group() {
  Fixture f;
  const int g1 = f.host.addGroup(Mode::Docked);
  const int g2 = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g1);
  f.host.add("b", "B", new QWidget, g2);
  f.host.setTabLocation("a", QTabWidget::East);
  CHECK(f.host.tabs("a")->tabPosition() == QTabWidget::East);
  CHECK(f.host.tabs("b")->tabPosition() == QTabWidget::South);
}

static void show_single_tab() {
  Fixture f;
  f.host.add("a", "A", new QWidget, f.host.addGroup(Mode::Docked));
  f.host.show("a");
  settle();
  CHECK(f.host.singleTab("a") && f.host.tabs("a")->tabBar()->isVisible());
  QMenu m;
  f.host.fillMenu(&m, "a");
  action(m, "Show Single Tab")->trigger();
  settle();
  CHECK(!f.host.singleTab("a") && !f.host.tabs("a")->tabBar()->isVisible());
}

static void tab_icons() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  QPixmap px(16, 16);
  px.fill(Qt::red);
  const QIcon icon(px);
  f.host.add("a", "Alpha", new QWidget, g, icon);
  f.host.add("b", "Beta", new QWidget, g);  // no icon: the text shows
  f.host.show("a");
  settle();
  QTabWidget *tabs = f.host.tabs("a");
  QTabBar *bar = tabs->tabBar();
  CHECK(bar->tabIcon(0).isNull() == false && bar->tabIcon(1).isNull());
  // The title stays as the tab's text: the accessible name screen readers
  // announce, even though IconTabBar paints only the icon.
  CHECK(bar->tabText(0) == "Alpha" && bar->tabText(1) == "Beta");
  CHECK(bar->tabToolTip(0) == "Alpha");
  CHECK(bar->tabRect(0).width() < bar->tabRect(1).width());
}

static void key_at_tab_and_title() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("a");
  settle();
  QTabWidget *tabs = f.host.tabs("a");
  CHECK(f.host.keyAt(tabs->tabBar(), tabCenter(tabs, 1)) == "b");
  CHECK(f.host.keyAt(f.host.dock("a"), QPoint()) == "a");  // its title bar: the one in front
  CHECK(f.host.keyAt(f.mdi, QPoint()).isEmpty());
}

static void mdi_window_menu_follows_the_tab_in_front() {
  Fixture f;
  const int g = f.host.addGroup(Mode::Mdi);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("b", "B", new QWidget, g);
  f.host.show("b");
  settle();
  QMenu *system = f.host.sub("a")->systemMenu();
  CHECK(action(*system, "Floating") != nullptr);
  emit system->aboutToShow();
  QAction *docked = action(*system, "Docked");
  CHECK(docked != nullptr);
  if (docked) docked->trigger();
  settle();
  CHECK(f.host.mode("a") == Mode::Docked);
}

// --- saving and restoring -------------------------------------------------

// Hyades's arrangement, as the Interface makes it before restoring.
static void eudoraGroups(Fixture &f, QWidget *pages[4] = nullptr) {
  const int left = f.host.addGroup(Mode::Docked);
  const int mdi = f.host.addGroup(Mode::Mdi, Qt::LeftDockWidgetArea, QSize(900, 360));
  const int bottom = f.host.addGroup(Mode::Docked, Qt::BottomDockWidgetArea, QSize(640, 420),
                                     QTabWidget::West);
  const char *keys[] = {"mailboxes", "personalities", "book", "report"};
  for (int i = 0; i < 4; ++i) {
    QWidget *page = new QWidget;
    if (pages) pages[i] = page;
    f.host.add(keys[i], QString(keys[i]).toUpper(), page, i < 2 ? left : mdi);
  }
  f.host.add("tasks", "TASKS", new QWidget, bottom);
}

static void round_trip() {
  Ini ini;
  {
    Fixture f;
    eudoraGroups(f);
    f.host.show("personalities");
    f.host.show("mailboxes");
    f.host.show("report");
    f.host.moveTo("tasks", f.host.groupOf("book"), 0);  // comes in front
    f.host.show("report");
    f.host.newGroup("personalities", Mode::Floating);
    f.host.setTabLocation("book", QTabWidget::North);
    f.host.setSingleTab("mailboxes", false);
    settle();
    f.host.save(ini.settings);
  }
  Fixture f;
  QWidget *pages[4];
  eudoraGroups(f, pages);
  f.host.restore(ini.settings);
  settle();
  CHECK(f.host.groups().size() == 3);
  CHECK(tabTexts(f.host.tabs("book")) == QStringList({"TASKS", "BOOK", "REPORT"}));
  CHECK(f.host.mode("book") == Mode::Mdi && f.host.shown("book"));
  CHECK(f.host.tabs("book")->currentWidget() == pages[3]);
  CHECK(f.host.tabs("book")->tabPosition() == QTabWidget::North);
  CHECK(tabTexts(f.host.tabs("mailboxes")) == QStringList({"MAILBOXES"}));
  CHECK(!f.host.singleTab("mailboxes") && f.host.shown("mailboxes"));
  CHECK(f.host.mode("personalities") == Mode::Floating && f.host.dock("personalities")->isFloating());
  CHECK(f.host.groupOf("personalities") != f.host.groupOf("mailboxes"));
}

static void save_after_window_hidden_keeps_shown() {
  Ini ini;
  Fixture f;
  eudoraGroups(f);
  f.host.show("mailboxes");
  settle();
  f.window->hide();
  settle();
  f.host.save(ini.settings);
  Fixture f2;
  eudoraGroups(f2);
  f2.host.restore(ini.settings);
  CHECK(f2.host.shown("mailboxes"));
}

static void restore_garbage_uses_defaults() {
  Ini ini;
  ini.settings.setValue("wazoo/version", 2);
  ini.settings.setValue("wazoo/groups", QStringList({"x", "-4", "7"}));
  ini.settings.setValue("wazoo/group-7/mode", "sideways");
  ini.settings.setValue("wazoo/group-7/members", QStringList({"nothing"}));
  ini.settings.setValue("wazoo/layout", QByteArray("junk"));
  Fixture f;
  eudoraGroups(f);
  const QList<int> before = f.host.groups();
  f.host.restore(ini.settings);
  settle();
  CHECK(f.host.groups() == before);
  CHECK(f.host.mode("mailboxes") == Mode::Docked && f.host.mode("book") == Mode::Mdi);
  CHECK(tabTexts(f.host.tabs("book")) == QStringList({"BOOK", "REPORT"}));
}

// The settings of the version with one tool per window: not read.
static void restore_old_format_is_ignored() {
  Ini ini;
  ini.settings.setValue("wazoo/mailboxes/mode", "mdi");
  ini.settings.setValue("wazoo/mailboxes/shown", true);
  Fixture f;
  eudoraGroups(f);
  f.host.restore(ini.settings);
  CHECK(f.host.mode("mailboxes") == Mode::Docked && !f.host.shown("mailboxes"));
}

// A tool the settings do not name stays in the group it was given.
static void restore_unlisted_tool_keeps_its_group() {
  Ini ini;
  {
    Fixture f;
    const int g = f.host.addGroup(Mode::Docked);
    f.host.add("a", "A", new QWidget, g);
    f.host.show("a");
    f.host.save(ini.settings);
  }
  Fixture f;
  const int g = f.host.addGroup(Mode::Docked);
  const int h = f.host.addGroup(Mode::Mdi);
  f.host.add("a", "A", new QWidget, g);
  f.host.add("new", "New", new QWidget, h);
  f.host.restore(ini.settings);
  settle();
  CHECK(f.host.groupOf("new") == h && f.host.mode("new") == Mode::Mdi);
  CHECK(f.host.shown("a"));
}

static void restore_offscreen_floating_is_reachable() {
  Ini ini;
  {
    Fixture f;
    f.host.add("t", "T", new QWidget, f.host.addGroup(Mode::Floating));
    f.host.show("t");
    settle();
    f.host.dock("t")->move(-20000, -20000);
    settle();
    f.host.save(ini.settings);
  }
  Fixture f;
  f.host.add("t", "T", new QWidget, f.host.addGroup(Mode::Docked));
  f.host.restore(ini.settings);
  settle();
  bool reachable = false;
  for (QScreen *screen : QGuiApplication::screens())
    reachable |= screen->availableGeometry().intersects(f.host.dock("t")->frameGeometry());
  CHECK(reachable);
  CHECK(f.host.shown("t") && !f.host.dock("t")->isHidden());
}

static void restore_tells_the_tools_in_front() {
  Ini ini;
  {
    Fixture f;
    eudoraGroups(f);
    f.host.show("mailboxes");
    f.host.show("report");
    f.host.save(ini.settings);
  }
  Fixture f;
  QStringList seen;
  f.host.showing = [&](const QString &key, bool opened) {
    seen << key + (opened ? "+" : "");
  };
  eudoraGroups(f);
  f.host.restore(ini.settings);
  seen.sort();
  CHECK(seen == QStringList({"mailboxes+", "report+"}));
}

static void quiet(QtMsgType type, const QMessageLogContext &, const QString &text) {
  if (text.contains("This plugin does not support")) return;
  std::fprintf(stderr, "%s%s\n", type == QtDebugMsg ? "" : "qt: ", qPrintable(text));
}

int main(int argc, char **argv) {
  qInstallMessageHandler(quiet);
  QApplication application(argc, argv);
  const std::vector<std::pair<const char *, std::function<void()>>> tests = {
      {"group_tabs_its_tools", group_tabs_its_tools},
      {"groups_stack_not_tab", groups_stack_not_tab},
      {"group_home_side_and_tab_location", group_home_side_and_tab_location},
      {"mdi_group_holds_tabs", mdi_group_holds_tabs},
      {"mode_moves_the_whole_group", mode_moves_the_whole_group},
      {"close_hides_the_group", close_hides_the_group},
      {"hide_hides_the_group", hide_hides_the_group},
      {"close_of_dock_hides_the_group", close_of_dock_hides_the_group},
      {"show_brings_its_tab_front", show_brings_its_tab_front},
      {"showing_tells_the_tool_in_front", showing_tells_the_tool_in_front},
      {"panel_menu_on_mdi_group_shows_its_window", panel_menu_on_mdi_group_shows_its_window},
      {"show_docks_floating_when_asked", show_docks_floating_when_asked},
      {"sub_created_once_per_group", sub_created_once_per_group},
      {"is_active_follows_focus", is_active_follows_focus},
      {"move_to_other_group", move_to_other_group},
      {"moving_the_last_tool_removes_its_group", moving_the_last_tool_removes_its_group},
      {"new_group_from_a_tool", new_group_from_a_tool},
      {"drop_on_a_tab_joins_its_group", drop_on_a_tab_joins_its_group},
      {"drop_on_a_group_page_appends", drop_on_a_group_page_appends},
      {"drop_in_its_own_bar_reorders", drop_in_its_own_bar_reorders},
      {"drop_on_blank_mdi_area_makes_a_group", drop_on_blank_mdi_area_makes_a_group},
      {"drop_on_status_bar_makes_a_group", drop_on_status_bar_makes_a_group},
      {"drop_on_another_window_does_nothing", drop_on_another_window_does_nothing},
      {"drag_a_tab_with_the_mouse", drag_a_tab_with_the_mouse},
      {"menu_lists_eudoras_items", menu_lists_eudoras_items},
      {"menu_actions_act_on_the_group", menu_actions_act_on_the_group},
      {"tab_location_per_group", tab_location_per_group},
      {"show_single_tab", show_single_tab},
      {"tab_icons", tab_icons},
      {"key_at_tab_and_title", key_at_tab_and_title},
      {"mdi_window_menu_follows_the_tab_in_front", mdi_window_menu_follows_the_tab_in_front},
      {"round_trip", round_trip},
      {"save_after_window_hidden_keeps_shown", save_after_window_hidden_keeps_shown},
      {"restore_garbage_uses_defaults", restore_garbage_uses_defaults},
      {"restore_old_format_is_ignored", restore_old_format_is_ignored},
      {"restore_unlisted_tool_keeps_its_group", restore_unlisted_tool_keeps_its_group},
      {"restore_offscreen_floating_is_reachable", restore_offscreen_floating_is_reachable},
      {"restore_tells_the_tools_in_front", restore_tells_the_tools_in_front},
  };
  int passed = 0;
  for (const auto &test : tests) {
    const int before = failures;
    test.second();
    if (failures == before) ++passed;
    else std::fprintf(stderr, "FAIL %s\n", test.first);
  }
  std::printf("wazoo_test: %d passed", passed);
  if (failures > 0) std::printf(", %zu failed", tests.size() - passed);
  std::printf("\n");
  return failures > 0 ? 1 : 0;
}
