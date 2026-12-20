// Wazoo windows, as Eudora called them: the tool windows (Mailboxes,
// Personalities, Task Status...). As in Eudora, tools live in groups: a
// group is a window of tabs, one per tool, and it is the group that is
// docked on a side of the main window, floats on its own, or is an
// ordinary window inside the main one (MDI). Dragging a tab moves its tool
// to another group, or out to a new one; a group left with no tool goes.
// A tool's page is made once and moved between groups, never destroyed,
// so whoever keeps pointers into it can go on using them.
// No Q_OBJECT, as in qt_shim.cpp: signals go to lambdas.
#pragma once

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDockWidget>
#include <QEvent>
#include <QGuiApplication>
#include <QMainWindow>
#include <QMap>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QSize>
#include <QStatusBar>
#include <QString>
#include <QStringList>
#include <QStyleOptionTab>
#include <QTabBar>
#include <QTabWidget>
#include <QWidget>
#include <algorithm>
#include <functional>
#include <optional>

namespace wazoo {

enum class Mode { Docked, Floating, Mdi };

// Tells when a dock or an MDI window is closed by the user (its X, Ctrl+W),
// as opposed to hidden by a tab or by the main window hiding. Says nothing
// once the Host that asked is gone.
class CloseWatch : public QObject {
 public:
  CloseWatch(QObject *parent, QObject *host, std::function<void()> closed)
      : QObject(parent), host_(host), closed_(std::move(closed)) {}

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    if (event->type() == QEvent::Close && host_) closed_();
    return QObject::eventFilter(object, event);
  }

 private:
  QPointer<QObject> host_;
  std::function<void()> closed_;
};

// A tab dragged with the mouse: the tab bar does not move it itself; where
// the button is let go decides (Host::dropAt).
class TabDrag : public QObject {
 public:
  TabDrag(QTabBar *bar, QObject *host, std::function<void(int index, const QPoint &global)> dropped)
      : QObject(bar), bar_(bar), host_(host), dropped_(std::move(dropped)) {
    bar->installEventFilter(this);
  }

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseMove &&
        type != QEvent::MouseButtonRelease)
      return QObject::eventFilter(object, event);
    auto *mouse = static_cast<QMouseEvent *>(event);
    const QPoint global = mouse->globalPosition().toPoint();
    if (type == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton) {
      index_ = bar_->tabAt(mouse->position().toPoint());
      start_ = global;
      dragging_ = false;
    } else if (type == QEvent::MouseMove && index_ >= 0 && (mouse->buttons() & Qt::LeftButton)) {
      if (!dragging_ && (global - start_).manhattanLength() >= QApplication::startDragDistance()) {
        dragging_ = true;
        QApplication::setOverrideCursor(Qt::DragMoveCursor);
      }
      if (dragging_) return true;
    } else if (type == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton) {
      const int index = index_;
      const bool dragged = dragging_;
      index_ = -1;
      dragging_ = false;
      if (dragged) {
        QApplication::restoreOverrideCursor();
        if (host_) dropped_(index, global);
        return true;
      }
    }
    return QObject::eventFilter(object, event);
  }

 private:
  QTabBar *bar_;
  QPointer<QObject> host_;
  std::function<void(int, const QPoint &)> dropped_;
  int index_ = -1;
  QPoint start_;
  bool dragging_ = false;
};

// A tab bar that paints only the icon of a tab that has one: the style
// option's text is cleared, so no label is drawn, while tabText keeps the
// tool's name — screen readers announce it, and the tooltip shows it to
// the mouse. Tabs without an icon keep their text as usual.
class IconTabBar : public QTabBar {
 public:
  // Twice Eudora's 16: the .ico files carry 32x32 images too, so the
  // icons stay sharp.
  explicit IconTabBar(QWidget *parent = nullptr) : QTabBar(parent) {
    setIconSize(QSize(32, 32));
  }

 protected:
  void initStyleOption(QStyleOptionTab *option, int index) const override {
    QTabBar::initStyleOption(option, index);
    if (!tabIcon(index).isNull()) option->text.clear();
  }

  QSize tabSizeHint(int index) const override {
    if (tabIcon(index).isNull()) return QTabBar::tabSizeHint(index);
    const QSize s = iconSize();
    return QSize(s.width() + 14, s.height() + 10);
  }

  QSize minimumTabSizeHint(int index) const override {
    return tabSizeHint(index);
  }
};

// A tab widget whose bar is an IconTabBar (QTabWidget::setTabBar is
// protected, so the replacement happens here).
class TabWidget : public QTabWidget {
 public:
  explicit TabWidget(QWidget *parent = nullptr) : QTabWidget(parent) {
    setTabBar(new IconTabBar(this));
  }
};

class Host {
 public:
  // Called once for each group's window inside the main one, when it is
  // made ("window-<group>"), before it shows.
  std::function<void(const QString &name, QMdiSubWindow *sub)> sub_created;
  // Called when a tool comes in front in a group on screen: opened when
  // the group has just been shown, else its tab was chosen.
  std::function<void(const QString &key, bool opened)> showing;
  // Showing a floating group docks it again: where a floating dock cannot
  // be dragged back nor its title bar right-clicked (Wayland).
  bool dock_floating_on_show = false;

  Host(QMainWindow &window, QMdiArea &mdi) : window_(window), mdi_(mdi) {
    // Groups docked on one side stack; they are not tabs of each other.
    window_.setDockOptions(window_.dockOptions() & ~QMainWindow::AllowTabbedDocks);
  }
  Host(const Host &) = delete;
  Host &operator=(const Host &) = delete;
  ~Host() {
    delete guard_;  // the widgets may outlive the Host: they stop calling it
    for (Group *g : groups_) delete g;
  }

  // A new group, hidden and empty; its id.
  int addGroup(Mode mode, Qt::DockWidgetArea home = Qt::LeftDockWidgetArea,
               QSize mdi_size = QSize(640, 420),
               QTabWidget::TabPosition tabs = QTabWidget::South) {
    return makeGroup(next_id_, mode, home, mdi_size, tabs);
  }

  // The tool as the last tab of the group; the page becomes the Host's.
  // With an icon the tab shows it alone (IconTabBar), the title staying as
  // the accessible name and the tooltip; without, the title shows as text.
  void add(const QString &key, const QString &title, QWidget *page, int group,
           const QIcon &icon = QIcon()) {
    Group *g = groupAt(group);
    if (!g || !page || tools_.contains(key)) return;
    Tool &t = tools_[key];
    t.key = key;
    t.title = title;
    t.page = page;
    t.group = group;
    g->tabs->addTab(page, title);
    if (!icon.isNull()) {
      const int i = g->tabs->count() - 1;
      g->tabs->setTabIcon(i, icon);
      g->tabs->setTabToolTip(i, title);
    }
    retitle(*g);
  }

  // Eudora's menu of a wazoo: Docked, Floating, MDI Child, Hide, Tab
  // Location with Show Single Tab; they act on the tool's group.
  void fillMenu(QMenu *menu, const QString &key) {
    if (!find(key)) return;
    auto *modes = new QActionGroup(menu);
    const std::pair<const char *, Mode> mode_items[] = {
        {"Docked", Mode::Docked}, {"Floating", Mode::Floating}, {"MDI Child", Mode::Mdi}};
    for (const auto &item : mode_items) {
      QAction *a = menu->addAction(item.first);
      a->setCheckable(true);
      a->setData("mode:" + modeName(item.second));
      modes->addAction(a);
      const Mode mode = item.second;
      QObject::connect(a, &QAction::triggered, menu, [this, key, mode] {
        setMode(key, mode);
        show(key);
      });
    }
    menu->addSeparator();
    QObject::connect(menu->addAction("Hide"), &QAction::triggered, menu,
                     [this, key] { hide(key); });
    menu->addSeparator();
    QMenu *location = menu->addMenu("Tab Location");
    auto *tabs = new QActionGroup(location);
    const std::pair<const char *, QTabWidget::TabPosition> tab_items[] = {
        {"Top", QTabWidget::North}, {"Bottom", QTabWidget::South},
        {"Left", QTabWidget::West}, {"Right", QTabWidget::East}};
    for (const auto &item : tab_items) {
      QAction *a = location->addAction(item.first);
      a->setCheckable(true);
      a->setData("tabs:" + tabName(item.second));
      tabs->addAction(a);
      const auto position = item.second;
      QObject::connect(a, &QAction::triggered, location,
                       [this, key, position] { setTabLocation(key, position); });
    }
    location->addSeparator();
    QAction *single = location->addAction("Show Single Tab");
    single->setCheckable(true);
    single->setData("single");
    QObject::connect(single, &QAction::triggered, location,
                     [this, key](bool on) { setSingleTab(key, on); });
    check(menu, key);
  }

  // The tool whose tab, or whose group's title bar, was clicked; empty
  // when none.
  QString keyAt(QWidget *clicked, const QPoint &global) const {
    for (const Group *g : groups_) {
      QTabBar *bar = g->tabs->tabBar();
      if (clicked != bar) continue;
      const int index = bar->tabAt(bar->mapFromGlobal(global));
      return index < 0 ? QString() : keyOf(g->tabs->widget(index));
    }
    for (QWidget *w = clicked; w && w != &window_; w = w->parentWidget())
      for (const Group *g : groups_)
        if (w == g->dock) return current(*g);
    return {};
  }

  // A tool let go at global over target, as a dragged tab: on a tab of a
  // group it goes there (in its own group it moves there), on a group it
  // goes last; on the free part of the MDI area or on the status bar it
  // becomes a new MDI group, as in Eudora. Whether it went anywhere.
  bool dropAt(const QString &key, QWidget *target, const QPoint &global) {
    Tool *t = find(key);
    if (!t || !t->page || !target) return false;
    Group *from = groupAt(t->group);
    for (Group *g : groups_) {
      QTabBar *bar = g->tabs->tabBar();
      if (target != bar) continue;
      const int index = bar->tabAt(bar->mapFromGlobal(global));
      if (g != from) return moveTo(key, g->id, index);
      if (index < 0) return false;
      place(key, g->id, index);
      return true;
    }
    for (Group *g : groups_) {
      const bool inside = g->dock == target || g->dock->isAncestorOf(target) ||
                          (g->sub && (g->sub == target || g->sub->isAncestorOf(target)));
      if (!inside) continue;
      if (g == from) return false;
      return moveTo(key, g->id);
    }
    if (target == mdi_.viewport()) {
      newGroup(key, Mode::Mdi, mdi_.viewport()->mapFromGlobal(global));
      return true;
    }
    for (QWidget *w = target; w; w = w->parentWidget())
      if (qobject_cast<QStatusBar *>(w) && w->parentWidget() == &window_) {
        newGroup(key, Mode::Mdi);
        return true;
      }
    return false;
  }

  // The tool into the group, at index (last when -1), in front and shown.
  bool moveTo(const QString &key, int group, int index = -1) {
    Tool *t = find(key);
    if (!t || !groupAt(group)) return false;
    const int from = t->group;
    place(key, group, index);
    dropIfEmpty(from);
    show(key);
    return true;
  }

  // The tool alone in a new group, shown; for an MDI one, at (in the MDI
  // area) or where the area puts it. Its id, or -1.
  int newGroup(const QString &key, Mode mode, std::optional<QPoint> at = std::nullopt) {
    Tool *t = find(key);
    if (!t) return -1;
    const Group *from = groupAt(t->group);
    // Eudora's new group: four fifths of the MDI area.
    QSize size(mdi_.viewport()->width() * 4 / 5, mdi_.viewport()->height() * 4 / 5);
    if (size.width() < 200 || size.height() < 150) size = from ? from->mdi_size : QSize(640, 420);
    const int id = makeGroup(next_id_, mode, from ? from->home : Qt::LeftDockWidgetArea, size,
                             QTabWidget::South);
    moveTo(key, id, 0);
    Group *g = groupAt(id);
    if (at && g && g->sub) g->sub->move(*at);
    return id;
  }

  void save(QSettings &settings) const {
    settings.beginGroup("wazoo");
    // What older versions wrote, and the windows of groups that are gone.
    for (const QString &child : settings.childGroups()) {
      bool ok = false;
      const int id = child.startsWith("window-") ? child.mid(7).toInt(&ok) : -1;
      if (!ok || !groups_.contains(id)) settings.remove(child);
    }
    QStringList ids;
    for (const Group *g : groups_) {
      ids << QString::number(g->id);
      const QString p = QString("group-%1/").arg(g->id);
      settings.setValue(p + "members", members(g->id));
      settings.setValue(p + "mode", modeName(g->mode));
      settings.setValue(p + "shown", g->shown);
      settings.setValue(p + "tabs", tabName(g->position));
      settings.setValue(p + "single", g->single);
      settings.setValue(p + "current", current(*g));
      settings.setValue(p + "home", areaName(g->home));
    }
    settings.setValue("version", 2);
    settings.setValue("groups", ids);
    settings.setValue("layout", window_.saveState());
    settings.endGroup();
  }

  // What save wrote. Settings of another version, or with no group that
  // can be read, change nothing; a tool they do not name stays where it is.
  void restore(const QSettings &settings) {
    if (settings.value("wazoo/version").toInt() != 2) return;
    struct Saved {
      int id = -1;
      Mode mode = Mode::Docked;
      Qt::DockWidgetArea home = Qt::LeftDockWidgetArea;
      QTabWidget::TabPosition tabs = QTabWidget::South;
      bool single = true, shown = false;
      QString current;
      QStringList members;
    };
    QList<Saved> saved;
    QSet<int> ids;
    QSet<QString> claimed;
    for (const QString &name : settings.value("wazoo/groups").toStringList()) {
      Saved s;
      bool ok = false;
      s.id = name.toInt(&ok);
      if (!ok || s.id < 0 || s.id > 9999 || ids.contains(s.id)) continue;
      const QString p = QString("wazoo/group-%1/").arg(s.id);
      bool known = false;
      s.mode = modeOf(settings.value(p + "mode").toString(), &known);
      if (!known) continue;
      s.tabs = tabOf(settings.value(p + "tabs").toString(), &known);
      s.home = areaOf(settings.value(p + "home").toString());
      s.single = settings.value(p + "single", true).toBool();
      s.shown = settings.value(p + "shown").toBool();
      s.current = settings.value(p + "current").toString();
      for (const QString &key : settings.value(p + "members").toStringList())
        if (tools_.contains(key) && !claimed.contains(key)) s.members << key;
      if (s.members.isEmpty()) continue;
      for (const QString &key : s.members) claimed.insert(key);
      ids.insert(s.id);
      saved << s;
    }
    if (saved.isEmpty()) return;
    quiet_ = true;
    for (const Saved &s : saved) {
      if (groupAt(s.id)) continue;
      const Group *from = groupAt(tools_[s.members.first()].group);
      makeGroup(s.id, s.mode, s.home, from ? from->mdi_size : QSize(640, 420), s.tabs);
    }
    for (const Saved &s : saved)
      for (int i = 0; i < s.members.size(); ++i) place(s.members[i], s.id, i);
    for (int id : groups_.keys()) dropIfEmpty(id);
    for (const Saved &s : saved) {
      Group &g = *groups_[s.id];
      g.mode = s.mode;
      g.home = s.home;
      g.position = s.tabs;
      g.tabs->setTabPosition(s.tabs);
      g.single = s.single;
      g.tabs->setTabBarAutoHide(!s.single);
    }
    const QByteArray layout = settings.value("wazoo/layout").toByteArray();
    if (!layout.isEmpty()) window_.restoreState(layout);  // false: keep the arrangement
    for (const Saved &s : saved) {
      Group &g = *groups_[s.id];
      g.mode = s.mode;  // as saved, whatever restoreState did
      setShown(g, s.shown);
      const Tool *front = find(s.current);
      if (front && front->group == s.id && front->page) g.tabs->setCurrentWidget(front->page);
      put(g);
    }
    // A floating group left on a screen that is gone comes back docked.
    for (Group *g : groups_)
      if (g->mode == Mode::Floating && !onScreen(g->dock->frameGeometry())) {
        g->mode = Mode::Docked;
        put(*g);
      }
    quiet_ = false;
    for (Group *g : groups_) tell(*g);
  }

  // The tool's group shown, with the tool in front.
  void show(const QString &key) {
    Tool *t = find(key);
    Group *g = t ? groupAt(t->group) : nullptr;
    if (!g) return;
    if (t->page) g->tabs->setCurrentWidget(t->page);
    setShown(*g, true);
    if (dock_floating_on_show && g->mode == Mode::Floating) g->mode = Mode::Docked;
    put(*g);
    if (g->mode == Mode::Mdi) {
      mdi_.setActiveSubWindow(g->sub);
    } else {
      g->dock->raise();
    }
    tell(*g);
  }

  // The tool's group hidden, all its tools with it, as Eudora's Hide.
  void hide(const QString &key) {
    Group *g = groupOf(find(key));
    if (!g) return;
    setShown(*g, false);
    put(*g);
  }

  void setMode(const QString &key, Mode mode) {
    Group *g = groupOf(find(key));
    if (!g || g->mode == mode) return;
    g->mode = mode;
    put(*g);
    if (g->shown && mode == Mode::Mdi) mdi_.setActiveSubWindow(g->sub);
  }

  Mode mode(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g ? g->mode : Mode::Mdi;
  }

  // Whether the user keeps its group open, even while the main window is
  // hidden.
  bool shown(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g && g->shown;
  }

  // Whether the user is working in it: in front, the keyboard focus in it.
  bool isActive(const QString &key) const {
    const Tool *t = find(key);
    const Group *g = groupOf(t);
    if (!g || !g->shown || !t->page || g->tabs->currentWidget() != t->page) return false;
    QWidget *focus = QApplication::focusWidget();
    const bool inside = focus && (focus == t->page || t->page->isAncestorOf(focus));
    if (g->mode == Mode::Mdi) return g->sub && mdi_.activeSubWindow() == g->sub && (!focus || inside);
    return inside;
  }

  void setTabLocation(const QString &key, QTabWidget::TabPosition position) {
    Group *g = groupOf(find(key));
    if (!g) return;
    g->position = position;
    g->tabs->setTabPosition(position);
  }

  QTabWidget::TabPosition tabLocation(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g ? g->position : QTabWidget::South;
  }

  // Show Single Tab: whether a group of one tool shows its tab.
  void setSingleTab(const QString &key, bool on) {
    Group *g = groupOf(find(key));
    if (!g) return;
    g->single = on;
    g->tabs->setTabBarAutoHide(!on);
  }

  bool singleTab(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g && g->single;
  }

  int groupOf(const QString &key) const {
    const Tool *t = find(key);
    return t ? t->group : -1;
  }

  QList<int> groups() const { return groups_.keys(); }

  // The tools of the group, in the order of its tabs.
  QStringList members(int group) const {
    QStringList out;
    if (const Group *g = groupAt(group))
      for (int i = 0; i < g->tabs->count(); ++i) out << keyOf(g->tabs->widget(i));
    return out;
  }

  QTabWidget *tabs(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g ? g->tabs : nullptr;
  }

  // The dock of the tool's group; hidden while the group is an MDI window.
  QDockWidget *dock(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g ? g->dock : nullptr;
  }

  // The window of the tool's group, while it is an MDI one.
  QMdiSubWindow *sub(const QString &key) const {
    const Group *g = groupOf(find(key));
    return g && g->mode == Mode::Mdi ? g->sub : nullptr;
  }

 private:
  struct Tool {
    QString key, title;
    QPointer<QWidget> page;
    int group = -1;
  };

  struct Group {
    int id = -1;
    QTabWidget *tabs = nullptr;  // in the dock, or in the MDI window
    QDockWidget *dock = nullptr;
    QMdiSubWindow *sub = nullptr;  // made when first an MDI window
    QPointer<QMenu> items;         // the Wazoo items in the window menu
    Mode mode = Mode::Docked;
    Qt::DockWidgetArea home = Qt::LeftDockWidgetArea;
    QSize mdi_size;
    QTabWidget::TabPosition position = QTabWidget::South;
    bool single = true;  // Eudora's Show Single Tab, checked at first
    bool shown = false;
    QString told;  // the tool showing was last called for, while shown
  };

  Tool *find(const QString &key) {
    auto it = tools_.find(key);
    return it == tools_.end() ? nullptr : &it.value();
  }
  const Tool *find(const QString &key) const {
    auto it = tools_.find(key);
    return it == tools_.end() ? nullptr : &it.value();
  }
  Group *groupAt(int id) const { return groups_.value(id, nullptr); }
  Group *groupOf(const Tool *t) const { return t ? groupAt(t->group) : nullptr; }

  QString keyOf(const QWidget *page) const {
    if (!page) return {};
    for (const Tool &t : tools_)
      if (t.page == page) return t.key;
    return {};
  }

  QString current(const Group &g) const { return keyOf(g.tabs->currentWidget()); }

  int makeGroup(int id, Mode mode, Qt::DockWidgetArea home, QSize mdi_size,
                QTabWidget::TabPosition position) {
    auto *g = new Group;
    g->id = id;
    g->mode = mode;
    g->home = home;
    g->mdi_size = mdi_size;
    g->position = position;
    groups_.insert(id, g);
    next_id_ = std::max(next_id_, id + 1);
    g->dock = new QDockWidget(&window_);
    g->dock->setObjectName(QString("wazoo-group-%1").arg(id));
    g->dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                         QDockWidget::DockWidgetClosable);
    g->tabs = new TabWidget;
    g->tabs->setDocumentMode(true);
    g->tabs->setTabPosition(position);
    g->tabs->setTabBarAutoHide(!g->single);
    g->dock->setWidget(g->tabs);
    window_.addDockWidget(home, g->dock);
    g->dock->hide();
    g->dock->installEventFilter(new CloseWatch(g->dock, guard_, [this, id] {
      if (Group *group = groupAt(id)) setShown(*group, false);
    }));
    // Qt's own menu of panels shows and hides a dock too; it still lists the
    // dock of a group made an MDI window, which then shows that instead.
    QObject::connect(g->dock->toggleViewAction(), &QAction::triggered, guard_,
                     [this, id](bool on) {
                       Group *group = groupAt(id);
                       if (!group) return;
                       setShown(*group, on);
                       if (group->mode == Mode::Mdi) {
                         put(*group);
                         if (on) mdi_.setActiveSubWindow(group->sub);
                       }
                       tell(*group);
                     });
    // The user drags a dock out of the window or back into it.
    QObject::connect(g->dock, &QDockWidget::topLevelChanged, guard_, [this, id](bool floating) {
      Group *group = groupAt(id);
      if (group && group->mode != Mode::Mdi) group->mode = floating ? Mode::Floating : Mode::Docked;
    });
    g->dock->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(g->dock, &QWidget::customContextMenuRequested, guard_,
                     [this, id](const QPoint &at) {
                       Group *group = groupAt(id);
                       if (!group) return;
                       const QPoint global = group->dock->mapToGlobal(at);
                       QMenu menu;
                       fillMenu(&menu, current(*group));
                       if (!menu.isEmpty()) menu.exec(global);
                     });
    QObject::connect(g->tabs, &QTabWidget::currentChanged, guard_, [this, id](int) {
      Group *group = groupAt(id);
      if (!group) return;
      retitle(*group);
      groupItems(*group);
      tell(*group);
    });
    QTabBar *bar = g->tabs->tabBar();
    bar->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(bar, &QWidget::customContextMenuRequested, guard_,
                     [this, id](const QPoint &at) {
                       Group *group = groupAt(id);
                       if (!group) return;
                       QTabBar *tab_bar = group->tabs->tabBar();
                       const int index = tab_bar->tabAt(at);
                       if (index < 0) return;
                       const QPoint global = tab_bar->mapToGlobal(at);
                       QMenu menu;
                       fillMenu(&menu, keyOf(group->tabs->widget(index)));
                       menu.exec(global);
                     });
    new TabDrag(bar, guard_, [this, id](int index, const QPoint &global) {
      Group *group = groupAt(id);
      if (!group || index < 0) return;
      dropAt(keyOf(group->tabs->widget(index)), widgetAt(global), global);
    });
    return id;
  }

  // The tool's tab into the group at index (last when -1), shown or not as
  // the group is.
  void place(const QString &key, int group, int index) {
    Tool *t = find(key);
    Group *to = groupAt(group);
    if (!t || !to || !t->page) return;
    Group *from = groupAt(t->group);
    if (from == to) {
      const int at = to->tabs->indexOf(t->page);
      const int last = to->tabs->count() - 1;
      const int want = index < 0 ? last : std::min(index, last);
      if (at >= 0 && at != want) to->tabs->tabBar()->moveTab(at, want);
      return;
    }
    if (from) from->tabs->removeTab(from->tabs->indexOf(t->page));
    t->group = group;
    to->tabs->insertTab(index < 0 ? to->tabs->count() : index, t->page, t->title);
    if (from) retitle(*from);
    retitle(*to);
  }

  // A group with no tool left goes, as in Eudora.
  void dropIfEmpty(int id) {
    Group *g = groupAt(id);
    if (!g || g->tabs->count() > 0) return;
    groups_.remove(id);
    window_.removeDockWidget(g->dock);
    g->dock->deleteLater();  // its tab bar may be the one being dragged
    if (g->sub) {
      g->sub->hide();
      g->sub->deleteLater();
    }
    delete g;
  }

  void setShown(Group &g, bool on) {
    g.shown = on;
    if (!on) g.told.clear();
  }

  // Tells the caller about the tool in front of a group on screen, once.
  void tell(Group &g) {
    if (quiet_ || !g.shown || !showing) return;
    const QString key = current(g);
    if (key.isEmpty() || key == g.told) return;
    const bool opened = g.told.isEmpty();
    g.told = key;
    showing(key, opened);
  }

  // The group's title, in its dock and its window: its tool in front's.
  void retitle(Group &g) {
    const Tool *t = find(current(g));
    const QString title = t ? t->title : QString();
    g.dock->setWindowTitle(title);
    if (g.sub) g.sub->setWindowTitle(title);
  }

  void ensureSub(Group &g) {
    if (g.sub) return;
    const int id = g.id;
    g.sub = new QMdiSubWindow;
    if (g.dock->widget() == g.tabs) g.dock->setWidget(nullptr);
    g.tabs->setParent(nullptr);
    g.sub->setWidget(g.tabs);
    mdi_.addSubWindow(g.sub);
    g.sub->resize(g.mdi_size);
    g.sub->hide();
    // Closing the window closes all its tools, as in Eudora.
    g.sub->installEventFilter(new CloseWatch(g.sub, guard_, [this, id] {
      if (Group *group = groupAt(id)) setShown(*group, false);
    }));
    // The window menu carries the Wazoo items of the tool in front.
    if (QMenu *system = g.sub->systemMenu()) {
      system->addSeparator();
      QObject::connect(system, &QMenu::aboutToShow, guard_, [this, id] {
        if (Group *group = groupAt(id)) groupItems(*group);
      });
    }
    groupItems(g);
    retitle(g);
    if (sub_created) sub_created(QString("window-%1").arg(id), g.sub);
  }

  void groupItems(Group &g) {
    QMenu *system = g.sub ? g.sub->systemMenu() : nullptr;
    if (!system) return;
    if (g.items) {
      for (QAction *a : g.items->actions()) system->removeAction(a);
      g.items->deleteLater();  // one of its actions may be running
    }
    g.items = new QMenu(g.sub);
    fillMenu(g.items, current(g));
    system->addActions(g.items->actions());
  }

  // What closing the window hid with it shows again.
  static void revive(Group &g) {
    if (g.tabs->isHidden()) g.tabs->show();
    QWidget *front = g.tabs->currentWidget();
    if (front && front->isHidden()) front->show();
  }

  // The tabs into the holder the group's mode wants, shown or hidden.
  void put(Group &g) {
    if (g.mode == Mode::Mdi) {
      g.dock->hide();
      if (!g.shown && !g.sub) return;  // made when first shown
      ensureSub(g);
      if (g.sub->widget() != g.tabs) {
        if (g.dock->widget() == g.tabs) g.dock->setWidget(nullptr);
        g.tabs->setParent(nullptr);
        g.sub->setWidget(g.tabs);
      }
      if (g.shown) {
        revive(g);
        g.sub->show();
      } else {
        g.sub->hide();
      }
    } else {
      if (g.sub) {
        if (g.sub->widget() == g.tabs) g.sub->setWidget(nullptr);
        g.sub->hide();
      }
      if (g.dock->widget() != g.tabs) {
        g.tabs->setParent(nullptr);
        g.dock->setWidget(g.tabs);
      }
      revive(g);
      const bool floating = g.mode == Mode::Floating;
      if (g.dock->isFloating() != floating) g.dock->setFloating(floating);
      g.dock->setVisible(g.shown);
    }
    retitle(g);
  }

  static QString areaName(Qt::DockWidgetArea area) {
    switch (area) {
      case Qt::RightDockWidgetArea: return "right";
      case Qt::TopDockWidgetArea: return "top";
      case Qt::BottomDockWidgetArea: return "bottom";
      default: return "left";
    }
  }
  static Qt::DockWidgetArea areaOf(const QString &name) {
    if (name == "right") return Qt::RightDockWidgetArea;
    if (name == "top") return Qt::TopDockWidgetArea;
    if (name == "bottom") return Qt::BottomDockWidgetArea;
    return Qt::LeftDockWidgetArea;
  }
  static QString modeName(Mode mode) {
    return mode == Mode::Docked ? "docked" : mode == Mode::Floating ? "floating" : "mdi";
  }
  static Mode modeOf(const QString &name, bool *known) {
    *known = true;
    if (name == "docked") return Mode::Docked;
    if (name == "floating") return Mode::Floating;
    if (name == "mdi") return Mode::Mdi;
    *known = false;
    return Mode::Docked;
  }
  static QString tabName(QTabWidget::TabPosition position) {
    switch (position) {
      case QTabWidget::North: return "top";
      case QTabWidget::West: return "left";
      case QTabWidget::East: return "right";
      default: return "bottom";
    }
  }
  static QTabWidget::TabPosition tabOf(const QString &name, bool *known) {
    *known = true;
    if (name == "top") return QTabWidget::North;
    if (name == "bottom") return QTabWidget::South;
    if (name == "left") return QTabWidget::West;
    if (name == "right") return QTabWidget::East;
    *known = false;
    return QTabWidget::South;
  }

  // The check marks of a menu from fillMenu, as the tool's group is now.
  void check(QMenu *menu, const QString &key) const {
    const Group *g = groupOf(find(key));
    if (!g) return;
    for (QAction *a : menu->actions()) {
      if (a->menu()) check(a->menu(), key);
      const QString data = a->data().toString();
      if (data.startsWith("mode:")) a->setChecked(data == "mode:" + modeName(g->mode));
      if (data.startsWith("tabs:")) a->setChecked(data == "tabs:" + tabName(g->position));
      if (data == "single") a->setChecked(g->single);
    }
  }

  // The widget under a point of the screen. Where the windowing system
  // cannot tell (Wayland, no screen), the windows of the application
  // looked at instead, floating docks first as they lie above.
  static QWidget *widgetAt(const QPoint &global) {
    if (QWidget *w = QApplication::widgetAt(global)) return w;
    QWidget *found = nullptr;
    for (QWidget *top : QApplication::topLevelWidgets()) {
      if (!top->isVisible() || !top->geometry().contains(global)) continue;
      if (!found || qobject_cast<QDockWidget *>(top)) found = top;
    }
    if (!found) return nullptr;
    QWidget *child = found->childAt(found->mapFromGlobal(global));
    return child ? child : found;
  }

  static bool onScreen(const QRect &frame) {
    for (QScreen *screen : QGuiApplication::screens())
      if (screen->availableGeometry().intersects(frame)) return true;
    return false;
  }

  QMainWindow &window_;
  QMdiArea &mdi_;
  QObject *guard_ = new QObject;  // what the widgets' signals call the Host through
  QMap<QString, Tool> tools_;
  QMap<int, Group *> groups_;
  int next_id_ = 0;
  bool quiet_ = false;  // restoring: showing is called at the end
};

}  // namespace wazoo
