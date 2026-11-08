// The interface of the spike: Eudora Pro's layout over rows that Ada owns.
// No Q_OBJECT anywhere, so the build needs no moc: signals go to lambdas.

#include "qt_shim.h"

#include <QtWidgets>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <exception>
#include <fcntl.h>
#include <functional>
#include <map>
#include <unistd.h>

namespace {

const auto process_start = std::chrono::steady_clock::now();

gd_log_fn log_line = nullptr;

void logf(const char *format, ...) {
  char line[2048];
  va_list args;
  va_start(args, format);
  std::vsnprintf(line, sizeof line, format, args);
  va_end(args);
  if (log_line) log_line(line);
}

void qtMessage(QtMsgType, const QMessageLogContext &, const QString &text) {
  logf("Qt: %s", qPrintable(text));
}

// An exception must not cross Qt, and GNAT turns a SIGSEGV into one: log it
// and keep the window alive.
class Application : public QApplication {
 public:
  using QApplication::QApplication;

  bool notify(QObject *receiver, QEvent *event) override {
    try {
      return QApplication::notify(receiver, event);
    } catch (...) {
      logf("ERR exception in event %d for %s", int(event->type()),
           receiver ? receiver->metaObject()->className() : "nothing");
      return false;
    }
  }
};

enum Column {
  Status, Priority, Attachment, Label, Who, Date, Size, Subject, Columns
};

struct Callbacks {
  gd_open_fn open;
  gd_cell_fn cell;
  gd_body_fn body;
  gd_sort_fn sort;
  gd_read_fn mark_read;
  gd_id_of_fn id_of;
  gd_row_of_fn row_of;
  gd_move_fn move;
  gd_commit_fn commit;
  gd_empty_fn empty;
  gd_set_fn priority;
  gd_set_fn label;
};

// Positions in the original bitmap strips, from Eudora's own sources.
enum ToolIcon {
  ToolTrash = 0, ToolIn = 1, ToolOut = 2, ToolCheck = 3, ToolNew = 4,
  ToolReply = 6, ToolReplyAll = 9, ToolForward = 10, ToolRedirect = 12,
  ToolPrevious = 16, ToolNext = 17, ToolAttach = 18, ToolBook = 20,
  ToolPrint = 21, ToolHelp = 22, ToolFind = 60
};
enum StatusIcon {
  StatusForwarded = 0, StatusReplied = 5, StatusRead = 6, StatusUnread = 7,
  StatusClip = 16, StatusLowest = 17, StatusLow = 18, StatusHigh = 20,
  StatusHighest = 21
};
enum TreeIcon {
  TreeFolder = 1, TreeMailbox = 3, TreeIn = 5, TreeOut = 6, TreeTrash = 8,
  TreeJunk = 9
};

class IconSet {
 public:
  IconSet() {
    const QString dir = QCoreApplication::applicationDirPath() + "/../icons/";
    large_ = cut(dir + "tbar32.bmp", 32);
    small_ = cut(dir + "tbar16.bmp", 16);
    status_ = cut(dir + "il_status.bmp", 16);
    tree_ = cut(dir + "il_mailtree.bmp", 16);
    headers_ << one(dir + "SortByStatus.bmp") << one(dir + "SortByPriority.bmp")
             << one(dir + "SortByAttachment.bmp");
  }

  QIcon large(int i) const { return pick(large_, i); }
  QIcon small(int i) const { return pick(small_, i); }
  QIcon status(int i) const { return pick(status_, i); }
  QIcon tree(int i) const { return pick(tree_, i); }
  QIcon header(int i) const { return pick(headers_, i); }

 private:
  // A missing picture costs its icon and an ERR, never the program.
  static QIcon pick(const QVector<QIcon> &set, int i) {
    return i >= 0 && i < set.size() ? set[i] : QIcon();
  }

  static QPixmap transparent(QPixmap pixmap) {
    pixmap.setMask(pixmap.createMaskFromColor(QColor(192, 192, 192)));
    return pixmap;
  }

  static QPixmap read(const QString &file) {
    QPixmap pixmap(file);
    if (pixmap.isNull())
      logf("ERR icons: cannot read %s\n", qPrintable(file));
    return pixmap;
  }

  static QVector<QIcon> cut(const QString &file, int size) {
    QVector<QIcon> set;
    const QPixmap strip = read(file);
    if (strip.isNull()) return set;
    for (int i = 0; i < strip.width() / size; ++i)
      set << QIcon(transparent(strip.copy(i * size, 0, size, size)));
    return set;
  }

  static QIcon one(const QString &file) {
    const QPixmap pixmap = read(file);
    return pixmap.isNull() ? QIcon() : QIcon(transparent(pixmap));
  }

  QVector<QIcon> large_, small_, status_, tree_, headers_;
};

const IconSet *icons = nullptr;

QIcon rowIcon(int column, const QString &value) {
  if (column == Attachment)
    return value == "1" ? icons->status(StatusClip) : QIcon();
  if (column == Priority)
    return value == "1"   ? icons->status(StatusHighest)
           : value == "2" ? icons->status(StatusHigh)
           : value == "4" ? icons->status(StatusLow)
           : value == "5" ? icons->status(StatusLowest)
                          : QIcon();
  if (value == "R") return icons->status(StatusReplied);
  if (value == "F") return icons->status(StatusForwarded);
  if (value.isEmpty()) return icons->status(StatusRead);
  return icons->status(StatusUnread);
}

class MailModel : public QAbstractTableModel {
 public:
  MailModel(int folder, int rows, Callbacks callbacks)
      : folder_(folder), rows_(rows), cb_(callbacks) {}

  int rowCount(const QModelIndex &parent) const override {
    return parent.isValid() ? 0 : rows_;
  }

  int columnCount(const QModelIndex &parent) const override {
    return parent.isValid() ? 0 : Columns;
  }

  QString text(int row, int column) const {
    char buf[512];
    const int n = cb_.cell(folder_, row, column, buf, sizeof buf);
    return QString::fromUtf8(buf, n);
  }

  QVariant data(const QModelIndex &index, int role) const override {
    const int column = index.column();
    if (role == Qt::TextAlignmentRole && column == Size)
      return int(Qt::AlignRight | Qt::AlignVCenter);
    if (column == Status || column == Priority || column == Attachment) {
      if (role == Qt::DecorationRole)
        return rowIcon(column, text(index.row(), column));
      return {};
    }
    if (role != Qt::DisplayRole) return {};
    return text(index.row(), column);
  }

  QVariant headerData(int section, Qt::Orientation orientation,
                      int role) const override {
    static const char *const labels[Columns] = {"",    "",     "",  "Label", "Who",
                                                "Date", "K", "Subject"};
    if (role == Qt::DecorationRole && orientation == Qt::Horizontal &&
        section <= Attachment)
      return icons->header(section);
    if (role != Qt::DisplayRole || orientation != Qt::Horizontal) return {};
    return QString::fromLatin1(labels[section]);
  }

  void sort(int column, Qt::SortOrder order) override {
    logf("sort column %d order %d of %d rows", column, int(order), rows_);
    QElapsedTimer timer;
    timer.start();
    emit layoutAboutToBeChanged();
    const QModelIndexList from = persistentIndexList();
    QVector<int> ids;
    ids.reserve(from.size());
    for (const QModelIndex &index : from) ids << cb_.id_of(folder_, index.row());
    cb_.sort(folder_, column, order == Qt::DescendingOrder);
    QModelIndexList to;
    to.reserve(from.size());
    for (int k = 0; k < from.size(); ++k)
      to << index(cb_.row_of(folder_, ids[k]), from[k].column());
    changePersistentIndexList(from, to);
    emit layoutChanged();
    logf("sort %d rows: %lld ms", rows_, (long long)timer.elapsed());
  }

  void reload() {
    beginResetModel();
    long total_k = 0;
    rows_ = cb_.open(folder_, &total_k);
    total_k_ = total_k;
    endResetModel();
  }

  void setPriority(int row, int value) {
    cb_.priority(folder_, row, value);
    emit dataChanged(index(row, Priority), index(row, Priority));
  }

  void setLabel(int row, int value) {
    cb_.label(folder_, row, value);
    emit dataChanged(index(row, Label), index(row, Label));
  }

  long totalK() const { return total_k_; }
  int id(int row) const { return cb_.id_of(folder_, row); }

  void setRead(int row, bool read) {
    cb_.mark_read(folder_, row, read ? 1 : 0);
    emit dataChanged(index(row, Status), index(row, Status));
  }

  QString body(int row) const {
    QByteArray buf(1 << 21, Qt::Uninitialized);
    const int n = cb_.body(folder_, row, buf.data(), buf.size());
    return QString::fromUtf8(buf.constData(), n);
  }

 private:
  int folder_;
  int rows_;
  long total_k_ = 0;
  Callbacks cb_;
};

struct Folder {
  QString name;
  int depth;
};

QList<Folder> folders;

void loadFolders(gd_folder_fn folder) {
  char buf[512];
  int depth = 0;
  for (int i = 0;; ++i) {
    const int n = folder(i, &depth, buf, sizeof buf);
    if (n < 0) break;
    folders << Folder{QString::fromUtf8(buf, n), depth};
  }
}

bool hasChildren(int i) {
  return i + 1 < folders.size() && folders[i + 1].depth > folders[i].depth;
}

QString menuLabel(QString name) { return name.replace('&', "&&"); }

const char *const empty_signature = "Standard";

bool applyTheme(const QString &theme) {
  QStyle *style = QStyleFactory::create(theme);
  if (style == nullptr) return false;
  QApplication::setStyle(style);
  QApplication::setPalette(QApplication::style()->standardPalette());
  return true;
}

void saveTheme(const QString &theme) {
  QSettings settings("GrumpyDove", "GrumpyDove");
  settings.setValue("theme", theme);
  settings.sync();
  if (settings.status() != QSettings::NoError)
    logf("ERR theme: cannot write %s\n",
                 qPrintable(settings.fileName()));
}

void restoreTheme() {
  const QString saved =
      QSettings("GrumpyDove", "GrumpyDove").value("theme", "Windows").toString();
  if (applyTheme(saved)) return;
  logf("ERR theme: no style called %s, using Windows\n",
               qPrintable(saved));
  applyTheme("Windows");
}

struct View {
  QMdiSubWindow *sub;
  QTableView *table;
  MailModel *model;
  QToolButton *counter;
};

class Interface {
 public:
  explicit Interface(Callbacks callbacks) : cb_(callbacks) {
    window_.setWindowTitle("GrumpyDove");
    window_.resize(1100, 720);
    window_.setCentralWidget(&mdi_);
    mdi_.setBackground(QColor(128, 128, 128));
    QObject::connect(&mdi_, &QMdiArea::subWindowActivated, &window_,
                     [this](QMdiSubWindow *active) {
                       logf("active window: %s",
                            active ? qPrintable(active->windowTitle())
                                   : "none");
                       for (auto &entry : views_)
                         if (entry.second.sub == active) view_ = &entry.second;
                     });
    buildMailboxes();
    buildMenus();
    buildToolBar();
    openNamed("In");
    window_.statusBar()->showMessage("For Help, press F1");
    window_.show();
    if (view_) view_->table->setFocus();
  }

  ~Interface() {
    // views_ dies before mdi_, whose windows would then report to it.
    for (auto &entry : views_) entry.second.sub->disconnect(&window_);
  }

 private:
  void notBuilt(const QString &what) {
    window_.statusBar()->showMessage(what + ": not in this first version",
                                     4000);
  }

  QAction *add(QMenu *menu, const QString &label, const QKeySequence &keys,
               std::function<void()> run) {
    QAction *action = menu->addAction(label);
    action->setShortcut(keys);
    action->setShortcutContext(Qt::ApplicationShortcut);
    QString name = label;
    name.remove('&');
    QObject::connect(action, &QAction::triggered, &window_, [run, name] {
      logf("menu: %s", qPrintable(name));
      run();
    });
    return action;
  }

  QAction *stub(QMenu *menu, const QString &label,
                const QKeySequence &keys = {}) {
    QString name = label;
    name.remove('&');
    return add(menu, label, keys, [this, name] { notBuilt(name); });
  }

  void transferTo(QMenu *menu, const QString &name, int target) {
    add(menu, name, {}, [this, target] { moveSelected(target); });
  }

  void buildMenus() {
    QMenuBar *bar = window_.menuBar();

    QMenu *file = bar->addMenu("&File");
    add(file, "&Check Mail", Qt::CTRL | Qt::Key_M, [this] {
      window_.statusBar()->showMessage("Would check mail in the background",
                                       4000);
    });
    stub(file, "&Send Queued Messages", Qt::CTRL | Qt::Key_T);
    file->addSeparator();
    add(file, "E&xit", Qt::CTRL | Qt::Key_Q, [this] { window_.close(); });

    QMenu *edit = bar->addMenu("&Edit");
    stub(edit, "&Find...", Qt::CTRL | Qt::Key_F);
    QMenu *sort = edit->addMenu("S&ort");
    const QList<QPair<QString, int>> sorts = {
        {"by &Status", Status},     {"by &Priority", Priority},
        {"by &Attachment", Attachment}, {"by &Label", Label},
        {"by S&ender", Who},        {"by &Date", Date},
        {"by Si&ze", Size},         {"by Su&bject", Subject},
    };
    for (const auto &entry : sorts) {
      const int column = entry.second;
      add(sort, "Sort " + entry.first, {}, [this, column] { sortBy(column); });
    }
    sort->addSeparator();
    add(sort, "&Group by Subject", {}, [this] { sortBy(Subject); });
    add(sort, "&Reverse Order", {}, [this] { reverseSort(); });

    QMenu *mailbox = bar->addMenu("&Mailbox");
    add(mailbox, "&In", Qt::CTRL | Qt::Key_I, [this] { openNamed("In"); });
    for (int i = 0; i < folders.size(); ++i)
      if (folders[i].name != "In")
        add(mailbox, menuLabel(folders[i].name), {},
            [this, i] { openMailbox(i); });

    QMenu *message = bar->addMenu("Messa&ge");
    add(message, "&New Message", Qt::CTRL | Qt::Key_N,
        [this] { compose("", "", ""); });
    add(message, "&Reply", Qt::CTRL | Qt::Key_R, [this] { reply(); });
    add(message, "&Forward", {}, [this] { forward(); });
    stub(message, "Re&direct");
    message->addSeparator();
    add(message, "&Delete", Qt::CTRL | Qt::Key_D, [this] { deleteSelected(); });
    QMenu *change = message->addMenu("&Change");
    QMenu *priority = change->addMenu("&Priority");
    const QStringList priorities = {"&Highest", "Hi&gh", "&Normal", "&Low",
                                "Lo&west"};
    for (int value = 1; value <= 5; ++value)
      add(priority, priorities[value - 1], {},
          [this, value] { setPriority(value); });
    QMenu *label = change->addMenu("&Label");
    add(label, "&None", {}, [this] { setLabel(0); });
    for (int value = 1; value <= 7; ++value)
      add(label, QString("Label &%1").arg(value), {},
          [this, value] { setLabel(value); });
    QMenu *status = change->addMenu("&Status");
    add(status, "&Unread", {}, [this] { markSelected(false); });
    add(status, "&Read", {}, [this] { markSelected(true); });

    QMenu *transfer = bar->addMenu("&Transfer");
    QList<QMenu *> levels{transfer};
    for (int i = 0; i < folders.size(); ++i) {
      const Folder &folder = folders[i];
      levels.resize(qMin(folder.depth + 1, int(levels.size())));
      QMenu *menu = levels.last();
      if (hasChildren(i)) {
        levels << menu->addMenu(menuLabel(folder.name));
      } else {
        transferTo(menu, menuLabel(folder.name), i);
      }
    }

    QMenu *special = bar->addMenu("&Special");
    stub(special, "Make &Filter...");
    stub(special, "Make &Nickname...", Qt::CTRL | Qt::Key_K);
    special->addSeparator();
    add(special, "&Empty Trash", {}, [this] { emptyTrash(); });

    QMenu *tools = bar->addMenu("T&ools");
    stub(tools, "&Filters");
    stub(tools, "&Nicknames", Qt::CTRL | Qt::Key_L);

    QMenu *themes = bar->addMenu("T&hemes");
    auto *theme_group = new QActionGroup(&window_);
    for (const QString &theme : QStyleFactory::keys()) {
      QAction *action = themes->addAction(theme);
      action->setCheckable(true);
      action->setChecked(
          theme.compare(QApplication::style()->name(), Qt::CaseInsensitive) ==
          0);
      theme_group->addAction(action);
      QObject::connect(action, &QAction::triggered, &window_, [theme] {
        if (applyTheme(theme)) saveTheme(theme);
      });
    }

    QMenu *windows = bar->addMenu("&Window");
    add(windows, "&Cascade", {}, [this] { mdi_.cascadeSubWindows(); });
    add(windows, "&Tile", {}, [this] { mdi_.tileSubWindows(); });
    add(windows, "Cl&ose", Qt::CTRL | Qt::Key_W,
        [this] { mdi_.closeActiveSubWindow(); });

    stub(bar->addMenu("&Help"), "&About GrumpyDove");
  }

  void buildToolBar() {
    QToolBar *bar = window_.addToolBar("Main");
    bar->setMovable(false);
    bar->setIconSize(QSize(32, 32));
    struct Tool {
      int index;  // -1 is a separator
      const char *tip;
      std::function<void()> run;
    };
    auto later = [this](const char *what) {
      return [this, what] { notBuilt(what); };
    };
    // The order of Eudora's own main toolbar.
    const QList<Tool> tools = {
        {ToolTrash, "Delete (Ctrl+D)", [this] { deleteSelected(); }},
        {-1, "", {}},
        {ToolIn, "In (Ctrl+I)", [this] { openNamed("In"); }},
        {ToolOut, "Out", [this] { openNamed("Out"); }},
        {-1, "", {}},
        {ToolCheck, "Check Mail (Ctrl+M)",
         [this] {
           window_.statusBar()->showMessage(
               "Would check mail in the background", 4000);
         }},
        {-1, "", {}},
        {ToolNew, "New Message (Ctrl+N)", [this] { compose("", "", ""); }},
        {ToolReply, "Reply (Ctrl+R)", [this] { reply(); }},
        {ToolReplyAll, "Reply to All", later("Reply to All")},
        {ToolForward, "Forward", [this] { forward(); }},
        {-1, "", {}},
        {ToolPrevious, "Previous Message", [this] { step(-1); }},
        {ToolNext, "Next Message", [this] { step(1); }},
        {-1, "", {}},
        {ToolAttach, "Attach File", later("Attach File")},
        {-1, "", {}},
        {ToolFind, "Find (Ctrl+F)", later("Find")},
        {-1, "", {}},
        {ToolBook, "Nicknames (Ctrl+L)", later("Nicknames")},
        {-1, "", {}},
        {ToolPrint, "Print", later("Print")},
        {-1, "", {}},
        {ToolHelp, "Help", later("Help")},
    };
    for (const Tool &tool : tools) {
      if (tool.index < 0) {
        bar->addSeparator();
        continue;
      }
      QAction *action = bar->addAction(icons->large(tool.index), tool.tip);
      auto run = tool.run;
      const QString tip = tool.tip;
      QObject::connect(action, &QAction::triggered, &window_, [run, tip] {
        logf("toolbar: %s", qPrintable(tip));
        run();
      });
    }
  }

  void buildMailboxes() {
    auto *dock = new QDockWidget("Mailboxes", &window_);
    dock->setFeatures(QDockWidget::DockWidgetMovable |
                      QDockWidget::DockWidgetFloatable);
    auto *tree = new QTreeWidget(dock);
    tree->setHeaderHidden(true);
    tree->setIndentation(14);
    tree->setUniformRowHeights(true);
    QList<QTreeWidgetItem *> parents;
    for (int i = 0; i < folders.size(); ++i) {
      const QString name = folders[i].name;
      parents.resize(qMin(folders[i].depth, int(parents.size())));
      auto *item = new QTreeWidgetItem(QStringList{name});
      item->setData(0, Qt::UserRole, i);
      if (parents.isEmpty()) tree->addTopLevelItem(item);
      else parents.last()->addChild(item);
      item->setIcon(0, icons->tree(hasChildren(i)   ? TreeFolder
                                   : name == "In"    ? TreeIn
                                   : name == "Out"   ? TreeOut
                                   : name == "Junk"  ? TreeJunk
                                   : name == "Trash" ? TreeTrash
                                                     : TreeMailbox));
      if (hasChildren(i)) parents << item;
    }
    tree->expandAll();
    QObject::connect(tree, &QTreeWidget::itemActivated, &window_,
                     [this](QTreeWidgetItem *item, int) {
                       openMailbox(item->data(0, Qt::UserRole).toInt());
                     });
    dock->setWidget(tree);
    dock->setMinimumWidth(170);
    window_.addDockWidget(Qt::LeftDockWidgetArea, dock);
  }

  QToolButton *barButton(QHBoxLayout *layout, const QString &label) {
    auto *button = new QToolButton;
    button->setText(label);
    button->setAutoRaise(false);
    button->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(button);
    return button;
  }

  QToolButton *iconButton(QHBoxLayout *layout, int index, const QString &tip) {
    auto *button = new QToolButton;
    button->setIcon(icons->small(index));
    button->setIconSize(QSize(16, 16));
    button->setToolTip(tip);
    QObject::connect(button, &QToolButton::clicked, &window_,
                     [tip] { logf("button: %s", qPrintable(tip)); });
    button->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(button);
    return button;
  }

  void step(int delta) {
    if (currentRow() < 0) return;
    const int row = currentRow() + delta;
    if (row < 0 || row >= view_->model->rowCount({})) return;
    view_->table->selectRow(row);
    view_->table->scrollTo(view_->model->index(row, Status));
  }

  QHBoxLayout *commandBar(QVBoxLayout *outer) {
    auto *layout = new QHBoxLayout;
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);
    outer->addLayout(layout);
    return layout;
  }

  QVBoxLayout *sheet(QWidget *page) {
    auto *outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    return outer;
  }

  int folderNamed(const QString &name) const {
    for (int i = 0; i < folders.size(); ++i)
      if (folders[i].name == name) return i;
    return -1;
  }

  // The folder of the mailbox window that a pointer in views_ belongs to.
  int folderOf(const View *view) const {
    for (const auto &entry : views_)
      if (&entry.second == view) return entry.first;
    return -1;
  }

  void refresh(int folder) {
    cb_.commit(folder);
    const auto found = views_.find(folder);
    if (found == views_.end()) return;
    View &view = found->second;
    view.model->reload();
    QHeaderView *header = view.table->horizontalHeader();
    view.table->sortByColumn(header->sortIndicatorSection(),
                             header->sortIndicatorOrder());
    view.counter->setText(QString("%1/%2K/0K")
                              .arg(view.model->rowCount({}))
                              .arg(view.model->totalK()));
  }

  QList<int> selectedRows() const {
    QList<int> rows;
    if (!view_) return rows;
    for (const QModelIndex &index :
         view_->table->selectionModel()->selectedRows())
      rows << index.row();
    std::sort(rows.begin(), rows.end());
    return rows;
  }

  void moveSelected(int target) {
    const QList<int> rows = selectedRows();
    const int folder = folderOf(view_);
    if (rows.isEmpty() || folder < 0 || target < 0) return;
    if (folder == target) {
      window_.statusBar()->showMessage("Already in that mailbox", 4000);
      return;
    }
    const int first = rows.first();
    QVector<int> ids;
    for (int row : rows) ids << view_->model->id(row);
    int moved = 0;
    for (int id : ids) moved += cb_.move(folder, id, target);
    refresh(folder);
    refresh(target);
    const int left = view_->model->rowCount({});
    if (left > 0) view_->table->selectRow(qMin(first, left - 1));
    window_.statusBar()->showMessage(
        QString("Moved %1 of %2 to %3")
            .arg(moved)
            .arg(ids.size())
            .arg(folders[target].name),
        4000);
    logf("moved %d of %d from %s to %s", moved, int(ids.size()),
         qPrintable(folders[folder].name), qPrintable(folders[target].name));
  }

  void deleteSelected() {
    const int trash = folderNamed("Trash");
    if (trash < 0) {
      logf("ERR delete: there is no Trash mailbox");
      notBuilt("Delete without a Trash mailbox");
      return;
    }
    if (folderOf(view_) == trash) {
      window_.statusBar()->showMessage(
          "Already in Trash: use Special > Empty Trash", 4000);
      return;
    }
    moveSelected(trash);
  }

  void sortBy(int column) {
    if (!view_) return;
    view_->table->sortByColumn(
        column, view_->table->horizontalHeader()->sortIndicatorOrder());
  }

  void reverseSort() {
    if (!view_) return;
    QHeaderView *header = view_->table->horizontalHeader();
    view_->table->sortByColumn(header->sortIndicatorSection(),
                               header->sortIndicatorOrder() == Qt::AscendingOrder
                                   ? Qt::DescendingOrder
                                   : Qt::AscendingOrder);
  }

  void setPriority(int value) {
    for (int row : selectedRows()) view_->model->setPriority(row, value);
  }

  void setLabel(int value) {
    for (int row : selectedRows()) view_->model->setLabel(row, value);
  }

  void markSelected(bool read) {
    for (int row : selectedRows()) view_->model->setRead(row, read);
  }

  void emptyTrash() {
    const int trash = folderNamed("Trash");
    if (trash < 0) return;
    const int removed = cb_.empty(trash);
    refresh(trash);
    window_.statusBar()->showMessage(
        QString("Trash emptied: %1 messages").arg(removed), 4000);
    logf("empty trash: %d messages", removed);
  }

  void openNamed(const QString &name) {
    for (int i = 0; i < folders.size(); ++i)
      if (folders[i].name == name) {
        openMailbox(i);
        return;
      }
    notBuilt("Mailbox " + name);
  }

  void openMailbox(int folder) {
    logf("activate mailbox %d", folder);
    const auto found = views_.find(folder);
    if (found != views_.end()) {
      view_ = &found->second;
      view_->sub->show();
      mdi_.setActiveSubWindow(view_->sub);
      view_->table->setFocus();
      return;
    }

    QElapsedTimer timer;
    timer.start();
    long total_k = 0;
    const int rows = cb_.open(folder, &total_k);
    if (rows < 0) {
      window_.statusBar()->showMessage(
          folders[folder].name + " holds only other folders", 4000);
      return;
    }

    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);

    QToolButton *counter =
        barButton(bar, QString("%1/%2K/0K").arg(rows).arg(total_k));
    QObject::connect(iconButton(bar, ToolTrash, "Delete"),
                     &QToolButton::clicked, &window_,
                     [this] { deleteSelected(); });
    QObject::connect(iconButton(bar, ToolReply, "Reply"),
                     &QToolButton::clicked, &window_, [this] { reply(); });
    connectStub(iconButton(bar, ToolReplyAll, "Reply to All"), "Reply to All");
    QObject::connect(iconButton(bar, ToolForward, "Forward"),
                     &QToolButton::clicked, &window_, [this] { forward(); });
    connectStub(iconButton(bar, ToolRedirect, "Redirect"), "Redirect");
    bar->addStretch();

    auto *model = new MailModel(folder, rows, cb_);
    auto *table = new QTableView;
    model->setParent(table);
    table->setModel(model);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->setAlternatingRowColors(false);
    table->verticalHeader()->hide();
    table->verticalHeader()->setMinimumSectionSize(1);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->setIconSize(QSize(16, 16));
    table->verticalHeader()->setDefaultSectionSize(
        qMax(table->fontMetrics().height() + 2, 17));
    QHeaderView *header = table->horizontalHeader();
    header->setHighlightSections(false);
    header->setMinimumSectionSize(16);
    header->setStretchLastSection(true);
    const int widths[Columns - 1] = {22, 22, 22, 56, 180, 140, 44};
    for (int column = 0; column < Columns - 1; ++column)
      header->resizeSection(column, widths[column]);
    table->setSortingEnabled(true);
    table->sortByColumn(Date, Qt::AscendingOrder);
    outer->addWidget(table);

    QObject::connect(table, &QTableView::activated, &window_,
                     [this, model](const QModelIndex &index) {
                       openMessage(model, index.row());
                     });

    QMdiSubWindow *sub = mdi_.addSubWindow(page);
    // addSubWindow makes it delete itself on close: forget it then, and the
    // next opening builds a new one.
    QObject::connect(sub, &QObject::destroyed, &window_, [this, folder] {
      const auto gone = views_.find(folder);
      if (gone == views_.end()) return;
      if (view_ == &gone->second) view_ = nullptr;
      views_.erase(gone);
    });
    sub->setWindowTitle(folders[folder].name);
    sub->resize(820, 520);
    View &view = views_[folder];
    view = View{sub, table, model, counter};
    model->reload();
    table->sortByColumn(Date, Qt::AscendingOrder);
    view_ = &view;
    sub->show();

    if (rows > 0) {
      table->selectRow(rows - 1);
      table->scrollToBottom();
    }
    table->setFocus();
    logf("open %s, %d messages: %lld ms", qPrintable(folders[folder].name),
         rows, (long long)timer.elapsed());
  }

  void connectStub(QToolButton *button, const QString &what) {
    QObject::connect(button, &QToolButton::clicked, &window_,
                     [this, what] { notBuilt(what); });
  }

  int currentRow() const {
    if (!view_) return -1;
    const QModelIndex index = view_->table->currentIndex();
    return index.isValid() ? index.row() : -1;
  }

  QFont sheetFont() const {
    return QFontDatabase::systemFont(QFontDatabase::FixedFont);
  }

  QMdiSubWindow *child(QWidget *page, const QString &title, QWidget *focus) {
    QMdiSubWindow *sub = mdi_.addSubWindow(page);
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->setWindowTitle(title);
    sub->resize(640, 420);
    sub->show();
    focus->setFocus();
    return sub;
  }

  void openMessage(MailModel *model, int row) {
    logf("activate message row %d", row);
    QElapsedTimer timer;
    timer.start();
    model->setRead(row, true);
    const QString who = model->text(row, Who);
    const QString subject = model->text(row, Subject);

    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);
    auto *priority = new QComboBox;
    priority->addItems({"Normal", "High", "Low"});
    priority->setFocusPolicy(Qt::NoFocus);
    bar->addWidget(priority);
    bar->addWidget(new QLabel("Subject:"));
    auto *line = new QLineEdit(subject);
    line->setFocusPolicy(Qt::ClickFocus);
    bar->addWidget(line, 1);

    auto *text = new QPlainTextEdit(model->body(row));
    text->setReadOnly(true);
    text->setFont(sheetFont());
    outer->addWidget(text);

    child(page, who + ", " + subject, text);
    logf("open message \"%s\": %lld ms", qPrintable(subject),
         (long long)timer.elapsed());
  }

  void reply() {
    const int row = currentRow();
    if (row < 0) return;
    QString quoted;
    const QStringList lines = view_->model->body(row).split('\n');
    for (const QString &line : lines) quoted += ">" + line + "\n";
    compose(view_->model->text(row, Who),
            "Re: " + view_->model->text(row, Subject), quoted);
  }

  void forward() {
    const int row = currentRow();
    if (row < 0) return;
    compose("", "Fwd: " + view_->model->text(row, Subject),
            view_->model->body(row));
  }

  void compose(const QString &to, const QString &subject,
               const QString &content) {
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);

    auto choice = [bar](const QStringList &items) {
      auto *box = new QComboBox;
      box->addItems(items);
      box->setFocusPolicy(Qt::NoFocus);
      bar->addWidget(box);
    };
    choice({"Normal", "High", "Low"});
    choice({empty_signature, "None", "Alternate"});
    choice({"MIME", "Uuencode"});
    bar->addStretch();
    QToolButton *queue = barButton(bar, "Queue");

    auto *text = new QPlainTextEdit;
    text->setFont(sheetFont());
    text->setTabChangesFocus(false);
    text->setPlainText("To: " + to +
                       "\nFrom: you@example.org\nSubject: " + subject +
                       "\nCc: \nBcc: \nAttached: \n\n" + content);
    QTextCursor cursor = text->textCursor();
    cursor.setPosition(4 + to.size());
    text->setTextCursor(cursor);
    outer->addWidget(text);

    QMdiSubWindow *sub =
        child(page, subject.isEmpty() ? "No Recipient, No Subject" : subject,
              text);
    QObject::connect(queue, &QToolButton::clicked, sub, [this, sub] {
      window_.statusBar()->showMessage("Would queue the message", 4000);
      sub->close();
    });
  }

  QMainWindow window_;
  QMdiArea mdi_;
  Callbacks cb_;
  std::map<int, View> views_;
  View *view_ = nullptr;
};

long long since_start_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now() - process_start)
      .count();
}

}  // namespace

extern "C" int gd_run(gd_folder_fn folder, gd_open_fn open, gd_cell_fn cell,
                      gd_body_fn body, gd_sort_fn sort, gd_read_fn mark_read,
                      gd_id_of_fn id_of, gd_row_of_fn row_of, gd_move_fn move,
                      gd_commit_fn commit, gd_empty_fn empty, gd_log_fn log,
                      gd_set_fn priority, gd_set_fn label) {
  log_line = log;
  try {
    qInstallMessageHandler(qtMessage);
    static int argc = 1;
    static char name[] = "grumpydove";
    static char *argv[] = {name, nullptr};
    const QByteArray traces = qgetenv("HOME") +
                              "/.local/state/GrumpyDove/exceptions.log";
    const int traces_fd = ::open(traces.constData(),
                                 O_CREAT | O_WRONLY | O_APPEND, 0600);
    if (traces_fd >= 0) ::dup2(traces_fd, 2);
    Application application(argc, argv);
    restoreTheme();

    const IconSet icon_set;
    icons = &icon_set;
    loadFolders(folder);

    Interface interface(
        Callbacks{open, cell, body, sort, mark_read, id_of, row_of, move,
                  commit, empty, priority, label});
    QTimer::singleShot(0, [] {
      logf("usable window after %lld ms", since_start_ms());
    });
    return QApplication::exec();
  } catch (const std::exception &error) {
    logf("ERR interface: %s\n", error.what());
  } catch (...) {
    logf("ERR interface: unknown C++ exception\n");
  }
  return 1;
}
