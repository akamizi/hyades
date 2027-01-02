// The interface of the spike: Eudora Pro's layout over rows that Ada owns.
// No Q_OBJECT anywhere, so the build needs no moc: signals go to lambdas.

#include "gpg_shim.h"
#include "html_view.h"
#include "link_clean.h"
#include "styled_edit.h"
#include "qt_shim.h"
#include "themed_text.h"
#include "wazoo.h"

#include <QtDBus>
#include <hunspell.h>
#include <QtPrintSupport>
#include <QtWidgets>
#include <QChildEvent>
#include <QProxyStyle>
#include <QStyleOption>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <exception>
#include <fcntl.h>
#include <sys/file.h>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <pwd.h>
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

QString iconPath(const char *name) {
  return QCoreApplication::applicationDirPath() + "/../icons/" + name;
}

// The Eudora icon of a tool's tab: icons/tab-<key>.ico, copied from the
// released Eudora sources (icons/LICENSE).
QIcon tabIcon(const QString &key) {
  return QIcon(QCoreApplication::applicationDirPath() + "/../icons/tab-" + key +
               ".ico");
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
  Status, Star, Priority, Attachment, Label, Who, Date, Size, Subject, Junk,
  Columns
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
  gd_text_fn decrypt;
  gd_text_fn sender;
  gd_text_fn key_of;
  gd_header_fn header;
  gd_text_fn plain;
  gd_text_fn sheet;
  gd_compose_fn compose;
  gd_last_id_fn last_id;
  gd_find_start_fn find_start;
  gd_find_poll_fn find_poll;
  gd_find_cancel_fn find_cancel;
  gd_id_named_fn id_named;
  gd_claim_fn claim;
  gd_send_done_fn send_done;
  gd_send_start_fn send_start;
  gd_find_poll_fn send_poll;
  gd_find_start_fn imap_start;
  gd_find_poll_fn imap_poll;
  gd_absorb_fn absorb;
  gd_rescan_fn rescan;
  gd_can_hold_fn can_hold;
  gd_make_folder_fn make_folder;
  gd_can_hold_fn can_change;
  gd_make_folder_fn change_folder;
  gd_can_hold_fn forget;
  gd_can_hold_fn has_box;
  gd_can_hold_fn role_of;
  gd_place_fn place;
  gd_find_start_fn imap_create;
  gd_find_start_fn book_start;
  gd_find_poll_fn book_poll;
  gd_place_fn book_list;
  gd_queue_sent_fn queue_sent;
  gd_text_fn html;
  gd_text_fn images;
  gd_text_fn attachments;
  gd_text_fn path;
  gd_can_hold_fn unread;
  gd_set_fn status;
  gd_set_fn send_at;
  gd_place_fn due;
  gd_row_of_fn purge;
  gd_trash_fn set_trash;
  gd_set_fn star;
};

// Positions in the original bitmap strips, from Eudora's own sources.
enum ToolIcon {
  ToolTrash = 0, ToolIn = 1, ToolOut = 2, ToolCheck = 3, ToolNew = 4,
  ToolReply = 6, ToolReplyAll = 9, ToolForward = 10, ToolRedirect = 12,
  ToolPrevious = 16, ToolNext = 17, ToolAttach = 18, ToolBook = 20,
  ToolPrint = 21, ToolHelp = 22, ToolSend = 29, ToolJunk = 55, ToolFind = 60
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
    queued_ = one(dir + "StatusQueued.bmp");
    unsent_ = one(dir + "StatusUnsent.bmp");
    headers_ << one(dir + "SortByStatus.bmp") << one(dir + "SortByPriority.bmp")
             << one(dir + "SortByAttachment.bmp");
  }

  QIcon large(int i, int size = 32) const {
    if (i < 0 || i >= large_.size()) return QIcon();
    if (size == 32) return large_[i];
    const QPixmap tile = large_[i].pixmap(32, 32);
    if (tile.isNull()) return QIcon();
    return QIcon(tile.scaled(size, size, Qt::KeepAspectRatio,
                             Qt::SmoothTransformation));
  }
  QIcon small(int i) const { return pick(small_, i); }
  QIcon status(int i) const { return pick(status_, i); }
  QIcon tree(int i) const { return pick(tree_, i); }
  QIcon header(int i) const { return pick(headers_, i); }
  QIcon queued() const { return queued_; }
  QIcon unsent() const { return unsent_; }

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
  QIcon queued_, unsent_;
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
  if (value == "Q") return icons->queued();
  if (value == "D" || value == "Z") return icons->unsent();
  if (value == "S") return icons->status(StatusRead);
  if (value == "R") return icons->status(StatusReplied);
  if (value == "F") return icons->status(StatusForwarded);
  if (value.isEmpty()) return icons->status(StatusRead);
  return icons->status(StatusUnread);
}

// What a dragged summary carries: which program it comes from, the selection
// of that program's active mailbox being what moves.
const char *const drag_format = "application/x-hyades-messages";

QByteArray dragToken() { return QByteArray::number(QCoreApplication::applicationPid()); }

// Options > Date Display, as Eudora's: %1 time HH:mm, %2 date yyyy/MM/dd,
// %3 day of the week, %4 the zone, +hhmm: one width for every message.
struct DateDisplay {
  bool local = false;   // the sender's time zone, or this computer's
  bool aged = false;    // Fixed, or Age-sensitive
  QString fixed = "%2 %1 %4", recent = "%1", old = "%3", ancient = "%2";
  int hours_old = 24, hours_ancient = 168;
};
DateDisplay date_display;

void loadDateDisplay() {
  const QSettings o("Hyades", "Hyades");
  date_display.local = o.value("date/local", false).toBool();
  date_display.aged = o.value("date/aged", false).toBool();
  date_display.fixed = o.value("date/fixed", "%2 %1 %4").toString();
  if (date_display.fixed == "%1 %2 %4") date_display.fixed = "%2 %1 %4";  // the old default
  date_display.recent = o.value("date/recent", "%1").toString();
  date_display.old = o.value("date/old", "%3").toString();
  date_display.ancient = o.value("date/ancient", "%2").toString();
  date_display.hours_old = o.value("date/hoursold", 24).toInt();
  date_display.hours_ancient = o.value("date/hoursancient", 168).toInt();
}

// A Date header as the options want it, or "" when Qt cannot read it.
QString shownDate(const QString &header) {
  // RFC 5322 allows comments, "+0000 (UTC)", which Qt does not read.
  QString bare;
  int depth = 0;
  for (const QChar c : header) {
    if (c == '(') ++depth;
    else if (c == ')' && depth > 0) --depth;
    else if (depth == 0) bare += c;
  }
  // The day of the week is optional, and Qt refuses one that is wrong.
  bare = bare.simplified();
  const int comma = bare.indexOf(',');
  if (comma >= 0 && comma <= 9) bare = bare.mid(comma + 1).simplified();
  QDateTime when = QDateTime::fromString(bare, Qt::RFC2822Date);
  if (!when.isValid()) return QString();
  if (date_display.local) when = when.toLocalTime();
  QString format = date_display.fixed;
  if (date_display.aged) {
    const qint64 hours = when.secsTo(QDateTime::currentDateTime()) / 3600;
    format = hours < date_display.hours_old       ? date_display.recent
             : hours < date_display.hours_ancient ? date_display.old
                                                  : date_display.ancient;
  }
  const QLocale locale;
  const int off = when.offsetFromUtc() / 60;
  const QString zone = QString("%1%2%3")
                           .arg(off < 0 ? '-' : '+')
                           .arg(qAbs(off) / 60, 2, 10, QChar('0'))
                           .arg(qAbs(off) % 60, 2, 10, QChar('0'));
  QString out = format;
  out.replace("%1", when.time().toString("HH:mm"));
  out.replace("%2", when.date().toString("yyyy/MM/dd"));
  out.replace("%3", locale.dayName(when.date().dayOfWeek(), QLocale::ShortFormat));
  out.replace("%4", zone);
  return out.simplified();
}

// ------- Options > Spell Checking, with Hunspell and the system's dictionaries

struct SpellOptions {
  QString dictionary;  // e.g. it_IT; empty: the locale's, else en_US
  bool capitalized = false, all_caps = true, numbers = true, mixed = true;
  bool doubled = true, suggest = true, automatic = true, original = true,
       warn = false;
};
SpellOptions spelling;

QStringList dictionaryDirs() {
  return {"/usr/share/hunspell", "/usr/share/myspell", "/usr/share/myspell/dicts"};
}

QStringList dictionaries() {
  QStringList names;
  for (const QString &dir : dictionaryDirs())
    for (const QString &file : QDir(dir).entryList({"*.dic"}, QDir::Files))
      if (QFile::exists(dir + "/" + file.chopped(4) + ".aff")) names << file.chopped(4);
  names.removeDuplicates();
  names.sort();
  return names;
}

class Speller {
 public:
  ~Speller() { close(); }

  // The dictionary of the options, opened once; false if there is none.
  bool ready() {
    QString want = spelling.dictionary;
    const QStringList have = dictionaries();
    if (want.isEmpty() || !have.contains(want))
      want = have.contains(QLocale().name()) ? QLocale().name()
             : have.contains("en_US")        ? QString("en_US")
             : have.isEmpty()                ? QString()
                                             : have.first();
    if (want.isEmpty()) return false;
    if (handle_ && want == open_) return true;
    close();
    for (const QString &dir : dictionaryDirs()) {
      const QString base = dir + "/" + want;
      if (!QFile::exists(base + ".dic")) continue;
      handle_ = Hunspell_create(QFile::encodeName(base + ".aff").constData(),
                                QFile::encodeName(base + ".dic").constData());
      break;
    }
    if (!handle_) {
      logf("ERR spelling: cannot open the dictionary %s", qPrintable(want));
      return false;
    }
    open_ = want;
    utf8_ = QByteArray(Hunspell_get_dic_encoding(handle_)).toUpper() == "UTF-8";
    for (const QString &word : personal()) Hunspell_add(handle_, encode(word).constData());
    logf("spelling: dictionary %s", qPrintable(want));
    return true;
  }

  // A word the options leave out, or one the dictionary knows.
  bool fine(const QString &word) {
    if (word.size() < 2 || ignored_.contains(word)) return true;
    bool upper = false, lower = false, digit = false;
    for (const QChar ch : word) {
      if (ch.isDigit()) digit = true;
      else if (ch.isUpper()) upper = true;
      else if (ch.isLower()) lower = true;
    }
    if (digit && spelling.numbers) return true;
    if (upper && !lower && spelling.all_caps) return true;
    if (word[0].isUpper() && spelling.capitalized) return true;
    bool inner_upper = false;
    for (int i = 1; i < word.size(); ++i)
      if (word[i].isUpper()) inner_upper = true;
    if (inner_upper && lower && spelling.mixed) return true;
    if (!ready()) return true;
    return Hunspell_spell(handle_, encode(word).constData()) != 0;
  }

  QStringList suggestions(const QString &word) {
    QStringList found;
    if (!spelling.suggest || !ready()) return found;
    char **list = nullptr;
    const int n = Hunspell_suggest(handle_, &list, encode(word).constData());
    for (int i = 0; i < n; ++i)
      found << (utf8_ ? QString::fromUtf8(list[i]) : QString::fromLatin1(list[i]));
    if (list) Hunspell_free_list(handle_, &list, n);
    return found;
  }

  void ignore(const QString &word) { ignored_ << word; }

  // Add: in the personal list for good, ~/.local/share/Hyades/words.
  void add(const QString &word) {
    QFile file(QString::fromLocal8Bit(qgetenv("HOME")) + "/.local/share/Hyades/words");
    QDir().mkpath(QFileInfo(file).path());
    if (file.open(QIODevice::Append)) file.write((word + '\n').toUtf8());
    if (ready()) Hunspell_add(handle_, encode(word).constData());
  }

  void reopen() { close(); }

 private:
  QStringList personal() const {
    QFile file(QString::fromLocal8Bit(qgetenv("HOME")) + "/.local/share/Hyades/words");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
  }

  QByteArray encode(const QString &word) const {
    return utf8_ ? word.toUtf8() : word.toLatin1();
  }

  void close() {
    if (handle_) Hunspell_destroy(handle_);
    handle_ = nullptr;
    open_.clear();
  }

  Hunhandle *handle_ = nullptr;
  QString open_;
  bool utf8_ = true;
  QSet<QString> ignored_;  // Ignore All, while the program runs
};
Speller speller;

// The words of a line, with where each starts.
QList<QPair<int, QString>> wordsOf(const QString &line) {
  static const QRegularExpression word("[\\p{L}\\p{M}\\p{Nd}]+(?:['\u2019][\\p{L}\\p{M}]+)*");
  QList<QPair<int, QString>> found;
  for (auto it = word.globalMatch(line); it.hasNext();) {
    const auto m = it.next();
    found << qMakePair(int(m.capturedStart()), m.captured());
  }
  return found;
}

// Where the misspelled words of a body line are: start, length.
QList<QPair<int, int>> misspelled(const QString &line) {
  QList<QPair<int, int>> bad;
  if (spelling.original && line.startsWith('>')) return bad;
  const auto words = wordsOf(line);
  for (int i = 0; i < words.size(); ++i) {
    const QString &w = words[i].second;
    if (spelling.doubled && i > 0 && !w[0].isDigit() &&
        w.compare(words[i - 1].second, Qt::CaseInsensitive) == 0) {
      bad << qMakePair(words[i].first, int(w.size()));
      continue;
    }
    if (!speller.fine(w)) bad << qMakePair(words[i].first, int(w.size()));
  }
  return bad;
}

// Checking as you type: the body's misspelled words underlined, the
// header lines above the first empty one left alone.
class SpellHighlighter : public QSyntaxHighlighter {
 public:
  using QSyntaxHighlighter::QSyntaxHighlighter;

 protected:
  void highlightBlock(const QString &text) override {
    const bool body = previousBlockState() == 1;
    setCurrentBlockState(body || text.trimmed().isEmpty() ? 1 : 0);
    if (!body || !spelling.automatic) return;
    QTextCharFormat wrong;
    wrong.setUnderlineStyle(QTextCharFormat::WaveUnderline);
    wrong.setUnderlineColor(Qt::red);
    for (const auto &w : misspelled(text)) setFormat(w.first, w.second, wrong);
  }
};

// The seven labels: their names and colours, from Options > Labels.
QStringList label_names;
QList<QColor> label_colors;

void loadLabels() {
  const QSettings settings("Hyades", "Hyades");
  static const QList<QColor> base{{204, 51, 0},  {0, 102, 204}, {0, 153, 51},
                                  {153, 0, 153}, {204, 136, 0}, {0, 136, 136},
                                  {102, 102, 102}};
  label_names.clear();
  label_colors.clear();
  for (int i = 0; i < 7; ++i) {
    label_names << settings.value(QString("labels/name%1").arg(i + 1),
                                  QString("Label %1").arg(i + 1)).toString();
    const QColor color(settings.value(QString("labels/color%1").arg(i + 1),
                                      base[i].name()).toString());
    label_colors << (color.isValid() ? color : base[i]);
  }
}

// Told of a message read or unread by hand, so the tree's marks follow.
std::function<void(int folder)> read_changed;

class MailModel : public QAbstractTableModel {
 public:
  MailModel(int folder, int rows, long total_k, Callbacks callbacks)
      : folder_(folder), rows_(rows), total_k_(total_k), cb_(callbacks) {}

  Qt::ItemFlags flags(const QModelIndex &index) const override {
    return QAbstractTableModel::flags(index) | Qt::ItemIsDragEnabled;
  }

  QStringList mimeTypes() const override { return {drag_format}; }

  QMimeData *mimeData(const QModelIndexList &) const override {
    auto *data = new QMimeData;
    data->setData(drag_format, dragToken());
    return data;
  }

  Qt::DropActions supportedDragActions() const override {
    return Qt::MoveAction;
  }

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
    if (role == Qt::TextAlignmentRole && (column == Size || column == Junk))
      return int(Qt::AlignRight | Qt::AlignVCenter);
    if (column == Status || column == Priority || column == Attachment) {
      if (role == Qt::DecorationRole)
        return rowIcon(column, text(index.row(), column));
      return {};
    }
    if (role == Qt::FontRole) {  // unread: the whole line in bold
      if (text(index.row(), Status) != QString::fromUtf8("•")) return {};
      QFont font;
      font.setBold(true);
      return font;
    }
    if (role == Qt::ForegroundRole) {
      const int n = labelOf(index.row());
      return n > 0 ? QVariant(label_colors[n - 1]) : QVariant();
    }
    if (role != Qt::DisplayRole) return {};
    if (column == Label) {
      const int n = labelOf(index.row());
      return n > 0 ? label_names[n - 1] : QString();
    }
    if (column == Date) {
      const int id = cb_.id_of(folder_, index.row());
      auto found = dates_.constFind(id);
      if (found == dates_.constEnd()) {
        char buf[512];
        const int n = cb_.header(folder_, id, "date", buf, sizeof buf);
        QString shown = shownDate(QString::fromUtf8(buf, qMax(0, n)));
        if (shown.isEmpty()) shown = text(index.row(), column);
        found = dates_.insert(id, shown);
      }
      return *found;
    }
    return text(index.row(), column);
  }

  // After Options > Date Display: every date is shown again.
  void forgetDates() {
    dates_.clear();
    if (rows_ > 0) emit dataChanged(index(0, Date), index(rows_ - 1, Date));
  }

  // The cell says "Label N", or nothing.
  int labelOf(int row) const {
    const QString t = text(row, Label);
    const int n = t.startsWith("Label") ? t.mid(5).trimmed().toInt() : 0;
    return n >= 1 && n <= 7 ? n : 0;
  }

  QVariant headerData(int section, Qt::Orientation orientation,
                      int role) const override {
    static const char *const labels[Columns] = {"",    "Star", "",     "",
                                                "Label", "Who", "Date", "KB",
                                                "Subject", "Junk"};
    if (role == Qt::DecorationRole && orientation == Qt::Horizontal &&
        (section == Status || section == Priority || section == Attachment))
      // The icon strips hold Status, Priority, Attachment in this order.
      return icons->header(section == Status ? 0 : section == Priority ? 1 : 2);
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
    dates_.clear();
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

  void setStarred(int row, int value) {
    cb_.star(folder_, row, value);
    emit dataChanged(index(row, Star), index(row, Star));
  }

  // The cell says the star, or nothing.
  bool starredOf(int row) const {
    return text(row, Star) == QString::fromUtf8("★");
  }

  void setStatus(int row, int value) {
    cb_.status(folder_, row, value);
    emit dataChanged(index(row, 0), index(row, Columns - 1));
    if (read_changed) read_changed(folder_);
  }

  int folder() const { return folder_; }
  int rowOf(int id) const { return cb_.row_of(folder_, id); }
  long totalK() const { return total_k_; }
  int id(int row) const { return cb_.id_of(folder_, row); }

  void setRead(int row, bool read) {
    cb_.mark_read(folder_, row, read ? 1 : 0);
    emit dataChanged(index(row, 0), index(row, Columns - 1));
    if (read_changed) read_changed(folder_);
  }

  QString body(int row) const {
    QByteArray buf(1 << 21, Qt::Uninitialized);
    const int n = cb_.body(folder_, row, buf.data(), buf.size());
    return QString::fromUtf8(buf.constData(), n);
  }

 private:
  int folder_;
  int rows_;
  long total_k_;
  Callbacks cb_;
  mutable QHash<int, QString> dates_;  // shown dates by id, filled as drawn
};

// A wizard page whose Next can refuse what was typed.
class CheckedPage : public QWizardPage {
 public:
  using QWizardPage::registerField;
  std::function<bool()> check;
  bool validatePage() override { return !check || check(); }
};

struct Account {
  QString name, from, host, user, password;
  QString smtp_user, smtp_password;  // empty: the same as user and password
  QString book_url;  // set for an address book, kept in the same file
  int port = 587, security = 1;
  bool authenticate = true, check = true;
  QString incoming;  // for JMAP a host, or the https URL of its session
  int incoming_security = 1;  // 1 STARTTLS, 2 TLS, 3 JMAP (which sends too)
  int every = 10;  // minutes between automatic checks, 0 for none
  int last = 200;  // messages kept per mailbox, 0 for all
};

struct Folder {
  QString name;
  int depth;
};

// What Mail_Folders.Role_Of says of a mailbox on an account's server.
// RoleApart: drafts, archive, all, flagged or important.
enum { RoleSent = 1, RoleJunk = 2, RoleTrash = 3, RoleApart = 4 };

QList<Folder> folders;  // by number, which never changes while running
QList<int> shown;       // the numbers in the order of the tree
gd_folder_fn folder_source = nullptr;
gd_shown_at_fn shown_source = nullptr;

void loadFolders() {
  const gd_folder_fn folder = folder_source;
  char buf[512];
  int depth = 0;
  folders.clear();
  shown.clear();
  for (int at = 0, i; (i = shown_source(at)) >= 0; ++at) shown << i;
  for (int i = 0;; ++i) {
    const int n = folder(i, &depth, buf, sizeof buf);
    if (n < 0) break;
    folders << Folder{QString::fromUtf8(buf, n), depth};
  }
}

bool hasChildren(int i) {
  const int at = shown.indexOf(i);
  return at >= 0 && at + 1 < shown.size() &&
         folders[shown[at + 1]].depth > folders[i].depth;
}

// A mailbox by its place in the tree, the names above it and its own, so
// two of one name, an In in each account, are told apart.
QString folderPath(int i) {
  QStringList names{folders[i].name};
  int depth = folders[i].depth;
  for (int at = int(shown.indexOf(i)) - 1; at >= 0 && depth > 0; --at)
    if (folders[shown[at]].depth < depth) {
      depth = folders[shown[at]].depth;
      names.prepend(folders[shown[at]].name);
    }
  return names.join('/');
}

// Where a window was, its place and size, and whether it filled the area.
// Noted at each move, size or state change, written half a second after the
// last (not at every step of a drag), and at once when the window closes or
// hides. A mailbox's window (mdi) keeps key/geometry and key/maximized; the
// main window keeps saveGeometry() in key.
class PlaceMemory : public QObject {
 public:
  PlaceMemory(QWidget *window, const QString &key, bool mdi,
              bool withMaximized = true)
      : QObject(window), window_(window), key_(key), mdi_(mdi),
        withMaximized_(withMaximized) {
    timer_.setSingleShot(true);
    timer_.setInterval(500);
    QObject::connect(&timer_, &QTimer::timeout, this, [this] { flush(); });
    window->installEventFilter(this);
  }
  ~PlaceMemory() override { flush(); }

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    switch (event->type()) {
      case QEvent::Move:
      case QEvent::Resize:
      case QEvent::WindowStateChange:
        if (window_->isVisible() && !window_->isMinimized()) {
          note();
          timer_.start();
        }
        break;
      case QEvent::Close:
      case QEvent::Hide:
        flush();
        break;
      default:
        break;
    }
    return QObject::eventFilter(object, event);
  }

 private:
  void note() {
    if (mdi_) {
      if (window_->isMaximized()) {
        if (!withMaximized_) return;
        maximized_ = true;
      } else {
        maximized_ = false;
        geometry_ = window_->geometry();
      }
    } else {
      bytes_ = window_->saveGeometry();
    }
    dirty_ = true;
  }
  void flush() {
    timer_.stop();
    if (!dirty_) return;
    dirty_ = false;
    QSettings o("Hyades", "Hyades");
    if (!mdi_) {
      o.setValue(key_, bytes_);
      return;
    }
    if (withMaximized_) o.setValue(key_ + "/maximized", maximized_);
    if (geometry_.isValid()) o.setValue(key_ + "/geometry", geometry_);
  }

  QWidget *window_;
  QString key_;
  bool mdi_;
  bool withMaximized_;
  QTimer timer_;
  bool dirty_ = false, maximized_ = false;
  QRect geometry_;
  QByteArray bytes_;
};

QString menuLabel(QString name) { return name.replace('&', "&&"); }

const char *const empty_signature = "Standard";

// Eudora's windows have roomy title bars and controls clear of the corners,
// and its toolbar room between buttons. The stock styles glue the buttons to
// the edges and draw them too small. Done in the style, not a style sheet,
// so the style sheet chosen in Themes still applies to the toolbar.
class MdiStyle : public QProxyStyle {
 public:
  explicit MdiStyle(QStyle *base) : QProxyStyle(base) {}

  int pixelMetric(PixelMetric metric, const QStyleOption *option,
                  const QWidget *widget) const override {
    switch (metric) {
      case PM_TitleBarHeight: return bar_;
      case PM_TitleBarButtonSize: return button_;
      case PM_TitleBarButtonIconSize: return icon_;
      case PM_ToolBarItemSpacing: return 4;
      case PM_ToolBarItemMargin: return 2;
      case PM_ToolBarSeparatorExtent: return 10;
      default: return QProxyStyle::pixelMetric(metric, option, widget);
    }
  }

  QSize sizeFromContents(ContentsType type, const QStyleOption *option,
                         const QSize &size, const QWidget *widget) const override {
    if (type == CT_MdiControls)
      return QSize(2 * margin_ + 3 * button_ + 2 * gap_, button_ + 2 * pad_);
    // Toolbar buttons with room around the icon, as Eudora's.
    if (type == CT_ToolButton && widget && qobject_cast<QToolBar *>(widget->parentWidget()))
      return QProxyStyle::sizeFromContents(type, option, size, widget) + QSize(6, 6);
    return QProxyStyle::sizeFromContents(type, option, size, widget);
  }

  QRect subControlRect(ComplexControl control, const QStyleOptionComplex *option,
                       SubControl sub, const QWidget *widget) const override {
    const QRect rect = option->rect;
    const int y = rect.top() + (rect.height() - button_) / 2;
    if (control == CC_MdiControls) {
      const auto at = [&](int index) {
        return QRect(rect.left() + margin_ + index * (button_ + gap_), y,
                     button_, button_);
      };
      if (sub == SC_MdiMinButton) return at(0);
      if (sub == SC_MdiNormalButton) return at(1);
      if (sub == SC_MdiCloseButton) return at(2);
    } else if (control == CC_TitleBar) {
      const QRect close(rect.right() - margin_ - button_ + 1, y, button_, button_);
      const QRect max(close.left() - gap_ - button_, y, button_, button_);
      const QRect min(max.left() - gap_ - button_, y, button_, button_);
      const QRect sys(rect.left() + margin_, y, button_, button_);
      const auto *tb = qstyleoption_cast<const QStyleOptionTitleBar *>(option);
      const bool minimized = tb && (tb->titleBarState & Qt::WindowMinimized);
      const bool maximized = tb && (tb->titleBarState & Qt::WindowMaximized);
      switch (sub) {
        case SC_TitleBarCloseButton: return close;
        case SC_TitleBarMaxButton: return (minimized || maximized) ? QRect() : max;
        case SC_TitleBarNormalButton: return (minimized || maximized) ? max : QRect();
        case SC_TitleBarMinButton: return minimized ? QRect() : min;
        case SC_TitleBarSysMenu: return sys;
        case SC_TitleBarLabel: {
          const int left = sys.right() + 8;
          const int right = (minimized ? max : min).left() - gap_;
          return QRect(left, rect.top(), qMax(0, right - left), rect.height());
        }
        default: break;
      }
    }
    return QProxyStyle::subControlRect(control, option, sub, widget);
  }

 private:
  static constexpr int bar_ = 30;
  static constexpr int button_ = 24;
  static constexpr int icon_ = 18;
  static constexpr int margin_ = 6;
  static constexpr int gap_ = 4;
  static constexpr int pad_ = 3;
};

bool applyTheme(const QString &theme) {
  QStyle *base = QStyleFactory::create(theme);
  if (base == nullptr) return false;
  const QPalette palette = base->standardPalette();
  QApplication::setStyle(new MdiStyle(base));
  QApplication::setPalette(palette);
  return true;
}

void saveTheme(const QString &theme) {
  QSettings settings("Hyades", "Hyades");
  settings.setValue("theme", theme);
  settings.sync();
  if (settings.status() != QSettings::NoError)
    logf("ERR theme: cannot write %s\n",
                 qPrintable(settings.fileName()));
}

// Style sheets (.qss) laid over the style: any file under this folder,
// in subfolders as the Themes > Style Sheets menu shows them.
QString sheetsDir() {
  return QString::fromLocal8Bit(qgetenv("HOME")) + "/.local/share/Hyades/themes";
}

// The sheet at this path under sheetsDir(), or none for an empty one.
bool applySheet(const QString &relative) {
  if (relative.isEmpty()) {
    qApp->setStyleSheet(QString());
    return true;
  }
  QFile file(sheetsDir() + "/" + relative);
  if (!file.open(QIODevice::ReadOnly)) {
    logf("ERR theme: cannot read the style sheet %s", qPrintable(file.fileName()));
    return false;
  }
  qApp->setStyleSheet(QString::fromUtf8(file.readAll()));
  return true;
}

void restoreTheme() {
  const QSettings settings("Hyades", "Hyades");
  const QString saved = settings.value("theme", "Windows").toString();
  if (!applyTheme(saved)) {
    logf("ERR theme: no style called %s, using Windows\n", qPrintable(saved));
    applyTheme("Windows");
  }
  applySheet(settings.value("stylesheet").toString());
}

// Eudora's manual, p. 157: a summary dragged onto any mailbox of the tree.
class MailboxTree : public QTreeWidget {
 public:
  using QTreeWidget::QTreeWidget;
  std::function<void(int)> dropped;
  std::function<bool(int)> movable;
  std::function<void(int, int)> moved;  // a mailbox or folder, and where to

 protected:
  static constexpr const char *box_format = "application/x-hyades-mailbox";
  static bool ours(const QMimeData *data) {
    return data->data(drag_format) == dragToken() ||
           data->data(box_format).startsWith(dragToken() + ":");
  }
  void startDrag(Qt::DropActions) override {
    QTreeWidgetItem *item = currentItem();
    if (!item) return;
    const int number = item->data(0, Qt::UserRole).toInt();
    if (!movable(number)) return;
    auto *data = new QMimeData;
    data->setData(box_format, dragToken() + ":" + QByteArray::number(number));
    auto *drag = new QDrag(this);
    drag->setMimeData(data);
    drag->exec(Qt::MoveAction);
  }
  void dragEnterEvent(QDragEnterEvent *event) override {
    if (ours(event->mimeData())) event->acceptProposedAction();
  }
  void dragMoveEvent(QDragMoveEvent *event) override {
    QTreeWidgetItem *item = itemAt(event->position().toPoint());
    if (item && ours(event->mimeData())) {
      setCurrentItem(item);
      event->acceptProposedAction();
    } else {
      event->ignore();
    }
  }
  void dropEvent(QDropEvent *event) override {
    QTreeWidgetItem *item = itemAt(event->position().toPoint());
    if (!item || !ours(event->mimeData())) return;
    event->acceptProposedAction();
    const int target = item->data(0, Qt::UserRole).toInt();
    if (event->mimeData()->hasFormat(box_format))
      moved(event->mimeData()->data(box_format).split(':').last().toInt(), target);
    else
      dropped(target);
  }
};

struct View {
  QMdiSubWindow *sub;
  QTableView *table;
  MailModel *model;
  QToolButton *counter;
  QPlainTextEdit *preview;  // Options > Viewing Mail: the preview pane
  QTimer *read_timer;       // marks the previewed message read
};

// Options > Mailboxes, "Allow drag-select of messages": off, a drag that
// starts on an unselected summary selects nothing more.
class DragSelectGuard : public QObject {
 public:
  DragSelectGuard(QAbstractItemView *view, std::function<bool()> allowed)
      : QObject(view), view_(view), allowed_(std::move(allowed)) {}

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    if (event->type() == QEvent::MouseButtonPress) {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      const QModelIndex at = view_->indexAt(mouse->position().toPoint());
      started_on_unselected_ =
          !at.isValid() || !view_->selectionModel()->isSelected(at);
    } else if (event->type() == QEvent::MouseMove) {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      if ((mouse->buttons() & Qt::LeftButton) && started_on_unselected_ &&
          !allowed_())
        return true;
    }
    return QObject::eventFilter(object, event);
  }

 private:
  QAbstractItemView *view_;
  std::function<bool()> allowed_;
  bool started_on_unselected_ = false;
};

// Asks before the main window closes, as Extra Warnings want.
class CloseGuard : public QObject {
 public:
  using QObject::QObject;
  std::function<bool()> allow;

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    if (event->type() == QEvent::Close && allow && !allow()) {
      event->ignore();
      return true;
    }
    return QObject::eventFilter(object, event);
  }
};

extern "C" int gd_fetch_https(const char *url, size_t limit, char **out,
                              size_t *out_length, char *why, size_t why_cap);
extern "C" void gd_fetch_free(char *p);
extern "C" void gd_import_start(const char *config, int len);
extern "C" int gd_import_poll(char *buf, int cap, int *running);
extern "C" void gd_import_cancel(void);
extern "C" int gd_spool_take(const char *spool, int len);
extern "C" void gd_pgp_check(const char *path, int len);
extern "C" int gd_decrypt_file(const char *path, int len, char *buf, int cap);
extern "C" void gd_filing_start(const char *config, int len);
extern "C" int gd_filing_poll(char *buf, int cap, int *running);

// Eudora's minimized windows stay in a row at the bottom, in sight even
// under a maximized window; Qt puts a maximized window over them.
class MinimizedOnTop : public QObject {
 public:
  explicit MinimizedOnTop(QMdiArea &mdi) : QObject(&mdi), mdi_(mdi) {
    mdi_.viewport()->installEventFilter(this);
    QObject::connect(&mdi_, &QMdiArea::subWindowActivated, this,
                     [this](QMdiSubWindow *) { raiseSoon(); });
    for (QMdiSubWindow *sub : mdi_.subWindowList()) watch(sub);
  }

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    switch (event->type()) {
      case QEvent::ChildAdded:
      case QEvent::ChildPolished:
        if (auto *sub = qobject_cast<QMdiSubWindow *>(
                static_cast<QChildEvent *>(event)->child()))
          watch(sub);
        break;
      case QEvent::ZOrderChange:
      case QEvent::Show:
      case QEvent::WindowActivate:
      case QEvent::ActivationChange:
        if (qobject_cast<QMdiSubWindow *>(object)) raiseSoon();
        break;
      default:
        break;
    }
    return QObject::eventFilter(object, event);
  }

 private:
  void watch(QMdiSubWindow *sub) {
    if (watched_.contains(sub)) return;
    watched_.insert(sub);
    sub->installEventFilter(this);
    QObject::connect(sub, &QObject::destroyed, this,
                     [this, sub] { watched_.remove(sub); });
    QObject::connect(sub, &QMdiSubWindow::windowStateChanged, this,
                     [this](Qt::WindowStates, Qt::WindowStates) { raiseSoon(); });
    raiseSoon();
  }

  // Bottom to top: a minimized window is covered once a normal one is above.
  bool covered() const {
    bool minimized = false;
    for (QMdiSubWindow *sub : mdi_.subWindowList(QMdiArea::StackingOrder)) {
      if (!sub->isVisible()) continue;
      if (sub->isMinimized()) {
        minimized = true;
      } else if (minimized) {
        return true;
      }
    }
    return false;
  }

  void raiseSoon() {
    if (scheduled_ || raising_) return;
    scheduled_ = true;
    QTimer::singleShot(0, this, [this] {
      scheduled_ = false;
      if (!covered()) return;
      raising_ = true;
      for (QMdiSubWindow *sub : mdi_.subWindowList())
        if (sub->isVisible() && sub->isMinimized()) sub->raise();
      raising_ = false;
    });
  }

  QMdiArea &mdi_;
  QSet<QMdiSubWindow *> watched_;
  bool scheduled_ = false, raising_ = false;
};

// A subwindow stays inside the MDI area when the area changes size: a
// tiling window manager resizes the main window often, and a mailbox opened
// while the area was larger would otherwise keep its old geometry and show
// its contents past the right edge. Maximized subwindows follow the area by
// themselves; minimized ones are kept in sight by MinimizedOnTop.
class SubWindowsInside : public QObject {
 public:
  explicit SubWindowsInside(QMdiArea &mdi) : QObject(&mdi), mdi_(mdi) {
    mdi_.viewport()->installEventFilter(this);
  }

 protected:
  bool eventFilter(QObject *object, QEvent *event) override {
    if (event->type() == QEvent::Resize) {
      const QRect area = mdi_.viewport()->rect();
      for (QMdiSubWindow *sub : mdi_.subWindowList()) {
        if (!sub->isVisible() || sub->isMaximized() || sub->isMinimized()) continue;
        QRect kept(sub->geometry());
        kept.setSize(kept.size().boundedTo(area.size()));
        kept.moveTo(qBound(area.left(), kept.left(),
                           area.right() - kept.width() + 1),
                    qBound(area.top(), kept.top(),
                           area.bottom() - kept.height() + 1));
        if (kept != sub->geometry()) sub->setGeometry(kept);
      }
    }
    return QObject::eventFilter(object, event);
  }

 private:
  QMdiArea &mdi_;
};

class Interface {
 public:
  explicit Interface(Callbacks callbacks) : cb_(callbacks) {
    // Each step of the start that takes long goes in the log, to find why a
    // start is slow.
    QElapsedTimer started;
    started.start();
    const auto step = [&started](const char *what) {
      const qint64 ms = started.restart();
      if (ms >= 50) logf("start: %s took %lld ms", what, ms);
    };
    window_.setWindowTitle("Hyades");
    window_.resize(1100, 720);
    window_.restoreGeometry(
        QSettings("Hyades", "Hyades").value("main/geometry").toByteArray());
    window_.setCentralWidget(&mdi_);
    mdi_.setBackground(QColor(128, 128, 128));
    new MinimizedOnTop(mdi_);
    new SubWindowsInside(mdi_);
    QObject::connect(&mdi_, &QMdiArea::subWindowActivated, &window_,
                     [this](QMdiSubWindow *active) {
                       logf("active window: %s",
                            active ? qPrintable(active->windowTitle())
                                   : "none");
                       for (auto &entry : views_)
                         if (entry.second.sub == active) view_ = &entry.second;
                       // Each window's system menu has its own Close on
                       // Ctrl+W, which makes Window > Close's Ctrl+W
                       // ambiguous: then neither works. Theirs lose it.
                       const QKeySequence ctrl_w(Qt::CTRL | Qt::Key_W);
                       for (QMdiSubWindow *sub : mdi_.subWindowList()) {
                         if (!sub->systemMenu()) continue;
                         for (QAction *action : sub->systemMenu()->actions()) {
                           QList<QKeySequence> keys = action->shortcuts();
                           if (keys.removeAll(ctrl_w) > 0) action->setShortcuts(keys);
                         }
                       }
                     });
    step("main window");
    loadOptions();
    step("options");
    read_changed = [this](int folder) { markLater(folder); };
    offline_label_ = new QLabel("Offline");
    window_.statusBar()->addPermanentWidget(offline_label_);
    offline_label_->setVisible(offline_);
    // Attachments opened last time: their programs are done with them.
    QDir(openedPath()).removeRecursively();
    buildMailboxes();
    step("tool windows");
    buildMenus();
    step("menus");
    buildToolBar();
    applyDisplay();
    step("toolbar and display");
    close_guard_ = new CloseGuard(&window_);
    close_guard_->allow = [this] {
      if (!mayQuit()) return false;
      keepOpen();
      keepTools();
      return true;
    };
    window_.installEventFilter(close_guard_);
    // The tool windows as they were left, before the mailboxes open over them;
    // those whose rows are read on opening are opened, not just shown.
    wazoo_.restore(QSettings("Hyades", "Hyades"));
    step("tool windows' places");
    // Right-click on a tool's tab: its Wazoo menu; elsewhere, Qt's own.
    window_.setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(&window_, &QWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &) {
                       const QPoint at = QCursor::pos();
                       const QString key = wazoo_.keyAt(QApplication::widgetAt(at), at);
                       if (!key.isEmpty()) {
                         QMenu menu;
                         wazoo_.fillMenu(&menu, key);
                         menu.exec(at);
                         return;
                       }
                       QMenu *menu = window_.createPopupMenu();
                       if (!menu) return;
                       menu->exec(at);
                       delete menu;
                     });
    openIn();
    step("In");
    reopen();
    step("mailboxes open at the last exit");
    auto_check_ = new QTimer(&window_);
    QObject::connect(auto_check_, &QTimer::timeout, &window_, [this] {
      autoCheck();
      sendDue();
    });
    auto_check_->start(60 * 1000);
    QTimer::singleShot(3000, &window_, [this] { reorgStart(); });
    window_.statusBar()->showMessage("For Help, press F1");
    if (QSettings("Hyades", "Hyades").value("help/tips", true).toBool() &&
        QGuiApplication::platformName() != "offscreen")
      QTimer::singleShot(800, &window_, [this] { tipOfTheDay(); });
    window_.show();
    step("showing the main window");
    new PlaceMemory(&window_, "main/geometry", false);
    if (view_) view_->table->setFocus();
  }

  ~Interface() {
    read_changed = nullptr;
    {
      std::lock_guard<std::mutex> lock(alive_->mutex);
      alive_->open = false;
    }
    // Members die before mdi_, whose windows would then report to them.
    for (QMdiSubWindow *sub : mdi_.subWindowList()) sub->disconnect(&window_);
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

  void rereadFolders(bool changed = false) {
    if (cb_.rescan() == 0 && !changed) {
      // The same mailboxes, but the check may have learnt what they are.
      for (QTreeWidgetItemIterator it(mail_tree_); *it; ++it) setTreeIcon(*it);
      return;
    }
    loadFolders();
    fillTree();
    fillFolderMenus();
    updateTrash();
  }

  // Menus may be on the screen when mail arrives: deleteLater, not delete.
  void fillFolderMenus() {
    const QList<QAction *> old = mailbox_menu_->actions();
    for (int at = 1; at < old.size(); ++at) {  // In stays, with its shortcut
      mailbox_menu_->removeAction(old[at]);
      old[at]->deleteLater();
    }
    menu_boxes_.clear();
    add(mailbox_menu_, "&New...", {}, [this] { newFromMenu(false); });
    mailbox_menu_->addSeparator();
    for (int i : shown)
      if (folders[i].name != "In")
        menu_boxes_[i] = add(mailbox_menu_, menuLabel(folders[i].name), {},
                             [this, i] { openMailbox(i); });
    markLater();

    for (QAction *action : transfer_menu_->actions()) {
      transfer_menu_->removeAction(action);
      if (!action->menu()) action->deleteLater();
    }
    for (QMenu *menu : transfer_menu_->findChildren<QMenu *>(
             QString(), Qt::FindDirectChildrenOnly))
      menu->deleteLater();
    add(transfer_menu_, "&New...", {}, [this] { newFromMenu(true); });
    transfer_menu_->addSeparator();
    QList<QMenu *> levels{transfer_menu_};
    for (int i : shown) {
      const Folder &folder = folders[i];
      if (!cb_.has_box(i) && !hasChildren(i)) continue;  // nothing to choose yet
      levels.resize(qMin(folder.depth + 1, int(levels.size())));
      QMenu *menu = levels.last();
      if (hasChildren(i)) {
        levels << menu->addMenu(menuLabel(folder.name));
        if (cb_.has_box(i))  // a mailbox besides a parent
          transferTo(levels.last(), menuLabel(folder.name), i);
      } else {
        transferTo(menu, menuLabel(folder.name), i);
      }
    }
  }

  void setTreeIcon(QTreeWidgetItem *item) {
    const int i = item->data(0, Qt::UserRole).toInt();
    const QString name = folders[i].name;
    const int role = cb_.role_of(i);
    item->setIcon(0, icons->tree(hasChildren(i) || !cb_.has_box(i) ? TreeFolder
                                 : name == "In" ? TreeIn
                                 : name == "Out" || role == RoleSent ? TreeOut
                                 : name == "Junk" || role == RoleJunk ? TreeJunk
                                 : name == "Trash" || role == RoleTrash ? TreeTrash
                                                   : TreeMailbox));
  }

  void fillTree() {
    mail_tree_->clear();
    QList<QTreeWidgetItem *> parents;
    int hiding = -1;  // the depth of an unsubscribed mailbox left out, with all it holds
    for (int i : shown) {
      const QString name = folders[i].name;
      if (hiding >= 0 && folders[i].depth > hiding) continue;
      hiding = -1;
      if (!show_unsubscribed_ && name.endsWith(" (unsubscribed)")) {
        hiding = folders[i].depth;
        continue;
      }
      parents.resize(qMin(folders[i].depth, int(parents.size())));
      auto *item = new QTreeWidgetItem(QStringList{name});
      item->setData(0, Qt::UserRole, i);
      if (name.endsWith(" (unsubscribed)"))
        item->setForeground(0, QApplication::palette().color(QPalette::Disabled,
                                                             QPalette::Text));
      if (parents.isEmpty()) mail_tree_->addTopLevelItem(item);
      else parents.last()->addChild(item);
      setTreeIcon(item);
      if (hasChildren(i)) parents << item;
    }
    mail_tree_->expandAll();
    markLater();
  }

  // ------- Unread marks, as Eudora's: what holds unread mail is in bold,
  // a mailbox with their number. Out and Trash are never marked; a junk
  // mailbox is bold without a number, and does not make its account bold.

  // Folder -1: every mailbox is counted again.
  void markLater(int folder = -1) {
    if (folder < 0) unread_.clear();
    else unread_.remove(folder);
    if (!marks_timer_) {
      marks_timer_ = new QTimer(&window_);
      marks_timer_->setSingleShot(true);
      marks_timer_->setInterval(150);
      QObject::connect(marks_timer_, &QTimer::timeout, &window_,
                       [this] { markUnread(); });
    }
    marks_timer_->start();
  }

  // 0 counted, 1 junk, 2 never marked.
  int markKind(int i, int account, int junk) const {
    static const QStringList trash{"trash", QString::fromUtf8("gelöscht"),
                                   "deleted items", "deleted messages",
                                   "papierkorb"};
    QString name = folders[i].name;
    if (name.endsWith(" (unsubscribed)")) name.chop(15);
    const bool local = account >= 0 && folders[account].name == "Local";
    if (local && (name == "Out" || name == "Trash")) return 2;
    if (!local && (cb_.role_of(i) == RoleTrash || trash.contains(name.toLower())))
      return 2;
    if (local ? name == "Junk" : i == junk) return 1;
    return 0;
  }

  void markUnread() {
    QSet<int> bold;
    QHash<int, int> number;
    QList<int> above;  // the folders holding this one, outermost first
    int account = -1, junk = -1;
    for (int i : shown) {
      above.resize(qMin(folders[i].depth, int(above.size())));
      if (folders[i].depth == 0) {
        account = i;
        junk = junkFolder(i);
      }
      const int kind = markKind(i, account, junk);
      if (kind != 2 && cb_.has_box(i)) {
        auto found = unread_.constFind(i);
        if (found == unread_.constEnd()) found = unread_.insert(i, cb_.unread(i));
        if (*found > 0) {
          bold << i;
          if (kind == 0) {
            number[i] = *found;
            for (int a : above) bold << a;
          }
        }
      }
      above << i;
    }
    auto mark = [&](int i, const QString &base, auto set_text, QFont font,
                    auto set_font) {
      set_text(number.contains(i) ? QString("%1 (%2)").arg(base).arg(number[i])
                                  : base);
      font.setBold(bold.contains(i));
      set_font(font);
    };
    if (mail_tree_)
      for (QTreeWidgetItemIterator it(mail_tree_); *it; ++it) {
        QTreeWidgetItem *item = *it;
        const int i = item->data(0, Qt::UserRole).toInt();
        mark(i, folders[i].name, [item](const QString &t) { item->setText(0, t); },
             item->font(0), [item](const QFont &f) { item->setFont(0, f); });
      }
    for (auto it = menu_boxes_.constBegin(); it != menu_boxes_.constEnd(); ++it) {
      QAction *action = it.value();
      mark(it.key(), menuLabel(folders[it.key()].name),
           [action](const QString &t) { action->setText(t); }, action->font(),
           [action](const QFont &f) { action->setFont(f); });
    }
    if (menu_in_) {
      int in = -1;
      for (int i = 0; i < folders.size(); ++i)
        if (folders[i].depth == 0 && folders[i].name == "Dominant") in = i;
      if (in < 0) in = folderNamed("In");
      QAction *action = menu_in_;
      mark(in, "&In", [action](const QString &t) { action->setText(t); },
           action->font(), [action](const QFont &f) { action->setFont(f); });
    }
  }

  // Whatever has the focus: Qt's text fields and lists all have these slots.
  static void editCommand(const char *slot) {
    QWidget *widget = QApplication::focusWidget();
    if (!widget) return;
    // An HTML message is no Qt text widget: it has no slots to call.
    if (auto *view = dynamic_cast<HtmlView *>(widget)) {
      if (qstrcmp(slot, "copy") == 0) view->copy();
      else if (qstrcmp(slot, "selectAll") == 0) view->selectAll();
      return;
    }
    QMetaObject::invokeMethod(widget, slot);
  }

  void toggleCompose(bool encrypt) {
    Composer *c = activeComposer();
    if (!c) {
      say("Encrypt and Sign work on a composition window");
      return;
    }
    QToolButton *button = encrypt ? c->encrypt : c->sign;
    button->toggle();
    say(button->text() + (button->isChecked() ? ": on" : ": off"));
  }

  // Ask: the print dialog first; Print One goes straight to the printer of
  // Print Setup, as Eudora's.
  void printActive(bool ask = true) {
    QPlainTextEdit *text = activeText();
    QTextEdit *sheet = activeSheet();
    if (const auto found = text_files_.find(mdi_.activeSubWindow()); found != text_files_.end())
      text = found->edit;
    if (!text && !sheet) {
      say("Open a message to print it");
      return;
    }
    if (ask) {
      QPrintDialog dialog(&printer_, &window_);
      if (dialog.exec() != QDialog::Accepted) return;
    }
    if (text) text->print(&printer_);
    else sheet->print(&printer_);
    if (!ask) say("Printed on " + printer_.printerName());
  }

  // File > Save: a text file in front is written back; else the message
  // being written is saved, as before.
  void saveActive() {
    const auto found = text_files_.find(mdi_.activeSubWindow());
    if (found == text_files_.end()) {
      submit(false);
      return;
    }
    saveTextFile(mdi_.activeSubWindow());
  }

  // Eudora's text windows: File > New Text File and Open File, a plain text
  // to write and save; the File Browser opens them too.
  void openTextFile(const QString &path) {
    for (auto it = text_files_.begin(); it != text_files_.end(); ++it)
      if (!path.isEmpty() && it->path == path) {
        mdi_.setActiveSubWindow(it.key());
        return;
      }
    QString content;
    if (!path.isEmpty()) {
      QFile file(path);
      if (file.size() > 8 * 1024 * 1024) {
        say("Too big to open as text: " + path);
        return;
      }
      if (!file.open(QIODevice::ReadOnly)) {
        say("Cannot read " + path);
        return;
      }
      content = QString::fromUtf8(file.readAll());
    }
    auto *edit = new QPlainTextEdit;
    edit->setFont(sheetFont());
    edit->setPlainText(content);
    edit->document()->setModified(false);
    QMdiSubWindow *sub = child(edit, path.isEmpty() ? QString("Untitled") : QFileInfo(path).fileName(), edit);
    sub->resize(windowSize());
    text_files_[sub] = TextFile{edit, path};
    auto *guard = new CloseGuard(sub);
    sub->installEventFilter(guard);
    guard->allow = [this, sub] {
      const auto found = text_files_.find(sub);
      if (found == text_files_.end() || !found->edit->document()->isModified()) return true;
      const auto answer = QMessageBox::question(
          &window_, "Save", "Save the changes to " + sub->windowTitle() + "?",
          QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
      if (answer == QMessageBox::Cancel) return false;
      return answer == QMessageBox::Discard || saveTextFile(sub);
    };
    QObject::connect(edit->document(), &QTextDocument::modificationChanged, sub,
                     [sub](bool changed) {
      QString title = sub->windowTitle();
      if (title.endsWith(" *")) title.chop(2);
      sub->setWindowTitle(changed ? title + " *" : title);
    });
    QObject::connect(sub, &QObject::destroyed, &window_, [this, sub] { text_files_.remove(sub); });
  }

  bool saveTextFile(QMdiSubWindow *sub) {
    auto found = text_files_.find(sub);
    if (found == text_files_.end()) return false;
    QString path = found->path;
    if (path.isEmpty()) {
      path = QFileDialog::getSaveFileName(&window_, "Save Text File");
      if (path.isEmpty()) return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(found->edit->toPlainText().toUtf8()) < 0 || !file.commit()) {
      say("Cannot write " + path);
      return false;
    }
    found->path = path;
    found->edit->document()->setModified(false);
    sub->setWindowTitle(QFileInfo(path).fileName());
    say("Saved " + path);
    return true;
  }

  // Eudora's File Browser: the files of the home folder, in a Wazoo tab.
  // Double-click a text file to open it in a text window, another to open it
  // with the desktop's program once you agree; right-click to attach it to
  // the message being written.
  // The File Browser's icons: one for folders, one for files, from the
  // images built into Qt. Qt's own provider asks the icon theme for every
  // entry, and each name is searched through every folder the themes list
  // (thousands in ~/.icons, again and again for a name they lack): seconds
  // at start. The theme is not asked at all.
  static QIcon builtInIcon(const char *name) {
    const QString base = QString(":/qt-project.org/styles/commonstyle/images/") + name;
    QIcon icon;
    for (const char *size : {"-16.png", "-32.png", "-128.png"}) icon.addFile(base + size);
    return icon;
  }
  struct PlainFileIcons : QAbstractFileIconProvider {
    QIcon dir_ = builtInIcon("dirclosed");
    QIcon file_ = builtInIcon("file");
    QIcon icon(IconType type) const override {
      return type == File ? file_ : dir_;
    }
    QIcon icon(const QFileInfo &info) const override {
      return info.isDir() ? dir_ : file_;
    }
  };

  void buildFileBrowser() {
    files_model_ = new QFileSystemModel(&window_);
    static PlainFileIcons plain_icons;
    files_model_->setIconProvider(&plain_icons);
    files_model_->setRootPath(QDir::homePath());
    files_model_->setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot);
    auto *tree = new QTreeView;
    tree->setModel(files_model_);
    tree->setRootIndex(files_model_->index(QDir::homePath()));
    for (int column = 1; column < files_model_->columnCount(); ++column) tree->hideColumn(column);
    tree->setHeaderHidden(true);
    tree->setDragEnabled(true);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(tree, &QTreeView::activated, &window_, [this](const QModelIndex &index) {
      if (files_model_->isDir(index)) return;
      openBrowsedFile(files_model_->filePath(index));
    });
    QObject::connect(tree, &QWidget::customContextMenuRequested, &window_,
                     [this, tree](const QPoint &at) {
      const QModelIndex index = tree->indexAt(at);
      if (!index.isValid() || files_model_->isDir(index)) return;
      const QString path = files_model_->filePath(index);
      QMenu menu;
      QAction *open = menu.addAction("Open");
      QAction *attach = menu.addAction("Attach to the Message Being Written");
      attach->setEnabled(activeComposer() != nullptr || !composers_.isEmpty());
      QAction *chosen = menu.exec(tree->viewport()->mapToGlobal(at));
      if (chosen == open) openBrowsedFile(path);
      else if (chosen == attach) attachPath(path);
    });
    wazoo_.add("files", "File Browser", tree, left_group_, tabIcon("files"));
  }

  void openBrowsedFile(const QString &path) {
    const QMimeType type = QMimeDatabase().mimeTypeForFile(path);
    if (type.inherits("text/plain") && QFileInfo(path).size() <= 8 * 1024 * 1024) {
      openTextFile(path);
      return;
    }
    if (QMessageBox::question(&window_, "Open File",
                              "Open this file with the desktop's program for " +
                                  type.comment() + "?\n\n" + path) == QMessageBox::Yes)
      QDesktopServices::openUrl(QUrl::fromLocalFile(path));
  }

  // The file on the Attached line of the message being written (the one in
  // front, else one of those open).
  void attachPath(const QString &path) {
    Composer *c = activeComposer();
    if (!c && !composers_.isEmpty()) c = &composers_.begin().value();
    if (!c) {
      say("No message being written");
      return;
    }
    QTextDocument *doc = c->text->document();
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
      if (block.text().trimmed().isEmpty()) break;
      if (block.text().startsWith("Attached:", Qt::CaseInsensitive)) {
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::EndOfBlock);
        const bool empty = block.text().trimmed().size() == 9;
        cursor.insertText((empty ? "" : "; ") + path);
        say("Attached " + QFileInfo(path).fileName());
        return;
      }
    }
    say("The sheet has no Attached line");
  }

  // A message's file as it arrived, or nothing if it cannot be read.
  QByteArray rawMessage(int folder, int id) {
    char where[4096];
    const int n = cb_.path(folder, id, where, sizeof where);
    QFile file(QString::fromUtf8(where, qMax(0, n)));
    if (n <= 0 || !file.open(QIODevice::ReadOnly)) {
      logf("ERR save as: cannot read message %d of mailbox %d", id, folder);
      return {};
    }
    return file.readAll();
  }

  // Show Raw on a mailbox's right-click menu: the first message selected
  // as it arrived, headers and body, as plain text in a window of its own,
  // read-only; an encrypted message is shown as it arrived, never decrypted.
  void showRaw() {
    const QList<int> rows = selectedRows();
    if (!view_ || rows.isEmpty()) {
      say("Select a message in a mailbox first");
      return;
    }
    const int folder = view_->model->folder();
    const int id = view_->model->id(rows.first());
    const QByteArray file = rawMessage(folder, id);
    if (file.isEmpty()) {
      say("This message cannot be read");
      return;
    }
    auto *dialog = new QDialog(&window_);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QString title = header(folder, id, "subject").simplified();
    dialog->setWindowTitle("Raw: " + (title.isEmpty() ? QString("(no subject)") : title));
    dialog->resize(760, 600);
    auto *layout = new QVBoxLayout(dialog);
    auto *text = new QPlainTextEdit(QString::fromUtf8(file));
    text->setReadOnly(true);
    readable(text);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(text);
    dialog->show();
  }

  // File > Save As: the open message, or those selected in a mailbox, in a
  // file of the user's: as text, Date, From, To, Subject and what the
  // message window shows, or as it arrived, one as .eml, several as an mbox.
  // An encrypted message goes as it arrived either way, never decrypted.
  void saveAs() {
    QList<QPair<int, int>> chosen;
    int folder = 0, id = 0;
    if (messages_.contains(mdi_.activeSubWindow())) {
      if (currentMessage(&folder, &id)) chosen << qMakePair(folder, id);
    } else if (view_ && mdi_.activeSubWindow() == view_->sub) {
      for (int row : selectedRows()) chosen << qMakePair(view_->model->folder(), view_->model->id(row));
    }
    if (chosen.isEmpty()) {
      say("Open a message, or select messages in a mailbox, first");
      return;
    }
    const QString as_text = "Text (*.txt)";
    const QString as_mail = chosen.size() == 1 ? "Message as it arrived (*.eml)"
                                               : "Messages as they arrived (*.mbox)";
    const QString mail_suffix = chosen.size() == 1 ? "eml" : "mbox";
    QString name = safeName(header(chosen[0].first, chosen[0].second, "subject").trimmed());
    if (name == "attachment") name = "message";
    // The name's ending follows the kind chosen.
    QFileDialog dialog(&window_, "Save As", QDir::homePath());
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilters({as_text, as_mail});
    dialog.setDefaultSuffix("txt");
    dialog.selectFile(name + ".txt");
    QObject::connect(&dialog, &QFileDialog::filterSelected, &dialog,
                     [&dialog, as_mail, mail_suffix](const QString &chosen_filter) {
      const QString suffix = chosen_filter == as_mail ? mail_suffix : QString("txt");
      dialog.setDefaultSuffix(suffix);
      const QStringList now = dialog.selectedFiles();
      if (now.isEmpty()) return;
      const QFileInfo info(now[0]);
      if (info.fileName().isEmpty()) return;
      const QString was = info.suffix().toLower();
      if (was == "txt" || was == "eml" || was == "mbox")
        dialog.selectFile(info.completeBaseName() + "." + suffix);
    });
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
    const QString path = dialog.selectedFiles()[0];
    const bool raw = dialog.selectedNameFilter() == as_mail;
    QByteArray out;
    int written = 0;
    for (const auto &one : chosen) {
      const QByteArray file = rawMessage(one.first, one.second);
      if (file.isEmpty()) continue;
      if (raw && chosen.size() == 1) {
        out = file;
      } else if (raw) {
        // mboxrd: a "From " line before each, and a ">" more before any
        // line of the message that would look like one.
        char sender[1024];
        const int n = cb_.sender(one.first, one.second, sender, sizeof sender);
        QString address = QString::fromUtf8(sender, qMax(0, n)).section('\t', 1).trimmed();
        if (address.isEmpty() || address.contains(' ')) address = "MAILER-DAEMON";
        QDateTime when = QDateTime::fromString(
            header(one.first, one.second, "date").trimmed(), Qt::RFC2822Date);
        if (!when.isValid()) when = QDateTime::currentDateTimeUtc();
        const QDateTime utc = when.toUTC();
        out += "From " + address.toUtf8() + ' ' +
               QLocale::c().toString(utc, "ddd MMM ").toUtf8() +
               QByteArray::number(utc.date().day()).rightJustified(2, ' ') +
               QLocale::c().toString(utc, " hh:mm:ss yyyy").toUtf8() + '\n';
        for (const QByteArray &line : file.split('\n')) {
          QByteArray rest = line;
          while (rest.startsWith('>')) rest.remove(0, 1);
          out += (rest.startsWith("From ") ? ">" : "") + line + '\n';
        }
        if (!out.endsWith("\n\n")) out += '\n';
      } else {
        if (written > 0) out += '\n' + QByteArray(76, '-') + "\n\n";
        QByteArray text(1 << 24, Qt::Uninitialized);
        const int row = cb_.row_of(one.first, one.second);
        text.truncate(qMax(0, cb_.body(one.first, row, text.data(), text.size())));
        const bool sealed =
            text.startsWith("PGP: Encrypted") ||
            header(one.first, one.second, "content-type").toLower().startsWith("multipart/encrypted");
        out += sealed ? file : text;
        if (!out.endsWith('\n')) out += '\n';
      }
      ++written;
    }
    if (written == 0) {
      say("Nothing saved: see the log");
      return;
    }
    QSaveFile target(path);
    if (!target.open(QIODevice::WriteOnly) || target.write(out) != out.size() ||
        !target.commit()) {
      logf("ERR save as: cannot write %s", qPrintable(path));
      QMessageBox::warning(&window_, "Save As", "Cannot write " + path);
      return;
    }
    logf("save as: %d messages in %s", written, qPrintable(path));
    say(QString("Saved %1 of %2 messages in %3").arg(written).arg(chosen.size()).arg(path));
  }

  // File > Print Preview: what Print would print, page by page.
  void previewActive() {
    QPlainTextEdit *text = activeText();
    QTextEdit *sheet = activeSheet();
    if (!text && !sheet) {
      say("Open a message to see how it prints");
      return;
    }
    QPrinter printer;
    QPrintPreviewDialog dialog(&printer, &window_);
    dialog.setWindowTitle("Print Preview");
    QObject::connect(&dialog, &QPrintPreviewDialog::paintRequested, &window_,
                     [text, sheet](QPrinter *p) {
                       if (text) text->print(p);
                       else sheet->print(p);
                     });
    dialog.exec();
  }

  // Edit > Wrap Selection: the selected lines of the message being written
  // made into paragraphs again, broken at 76 characters as Word wrap does;
  // a quoted line keeps its "> " in front, a blank line parts paragraphs.
  void wrapSelection() {
    Composer *c = activeComposer();
    if (!c) {
      say("Wrap Selection works in a message being written");
      return;
    }
    QTextCursor cursor = c->text->textCursor();
    if (!cursor.hasSelection()) {
      say("Select the lines to wrap first");
      return;
    }
    // Whole lines, from the first selected to the last.
    const int a = qMin(cursor.anchor(), cursor.position());
    int b = qMax(cursor.anchor(), cursor.position());
    QTextCursor whole(c->text->document());
    whole.setPosition(a);
    whole.movePosition(QTextCursor::StartOfBlock);
    QTextCursor last(c->text->document());
    last.setPosition(b);
    if (last.positionInBlock() == 0 && b > a) last.movePosition(QTextCursor::PreviousCharacter);
    last.movePosition(QTextCursor::EndOfBlock);
    whole.setPosition(last.position(), QTextCursor::KeepAnchor);
    QStringList lines = whole.selectedText().split(QChar(0x2029));
    // The quote marks in front, "> > " say, and how long they run.
    const auto prefixOf = [](const QString &line, int *n) {
      *n = 0;
      while (*n < line.size() && (line[*n] == '>' || line[*n] == ' ')) ++*n;
      QString prefix = line.left(*n);
      if (!prefix.contains('>')) {
        *n = 0;
        return QString();
      }
      while (prefix.endsWith(' ')) prefix.chop(1);
      return prefix + ' ';
    };
    QStringList out;
    QString prefix, words;
    const auto flush = [&out, &prefix, &words] {
      if (words.isEmpty()) return;
      QString line = prefix;
      for (const QString &word : words.split(' ', Qt::SkipEmptyParts)) {
        if (line.size() > prefix.size() && line.size() + 1 + word.size() > 76) {
          out << line;
          line = prefix;
        }
        if (line.size() > prefix.size()) line += ' ';
        line += word;
      }
      out << line;
      words.clear();
    };
    for (const QString &line : lines) {
      int n = 0;
      const QString p = prefixOf(line, &n);
      const QString rest = line.mid(n).trimmed();
      if (rest.isEmpty()) {
        flush();
        out << (p.isEmpty() ? QString() : p.trimmed());
        prefix = p;
        continue;
      }
      if (p != prefix) flush();
      prefix = p;
      words += (words.isEmpty() ? QString() : QString(" ")) + rest;
    }
    flush();
    whole.beginEditBlock();
    whole.insertText(out.join('\n'));
    whole.endEditBlock();
    c->text->setTextCursor(whole);
  }

  static void listCommands(QMenu *menu, const QString &path, QStringList &lines) {
    for (QAction *action : menu->actions()) {
      QString label = action->text();
      label.remove('&');
      if (action->menu()) {
        listCommands(action->menu(), path + label + " > ", lines);
      } else if (!action->isSeparator() && !action->shortcut().isEmpty()) {
        lines << action->shortcut().toString(QKeySequence::NativeText)
                     .leftJustified(16) + path + label;
      }
    }
  }

  void showCommands() {
    QStringList lines;
    for (QAction *top : window_.menuBar()->actions())
      if (top->menu()) {
        QString label = top->text();
        label.remove('&');
        listCommands(top->menu(), label + " > ", lines);
      }
    QDialog dialog(&window_);
    dialog.setWindowTitle("Commands");
    dialog.resize(520, 520);
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QPlainTextEdit(lines.join('\n'));
    text->setReadOnly(true);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(text);
    dialog.exec();
  }

  // Special > Make Address Book Entry, as in Eudora: from Address Book
  // entries selected, a group of their nicknames; from messages, their
  // senders, or every recipient of a message sent.  The server address
  // books are in the accounts file: it is unlocked first, or only Local
  // would be offered.
  void makeBookEntry() {
    unlock([this](bool) {
      if (unlocking_) return;
      makeBookEntryNow();
    });
  }

  void makeBookEntryNow() {
    loadBook();
    loadRemote();
    QStringList items;
    if (wazoo_.isActive("book") && book_table_) {
      QList<int> rows;
      for (const QModelIndex &index : book_table_->selectionModel()->selectedRows())
        rows << index.row();
      std::sort(rows.begin(), rows.end());
      for (int row : rows)
        if (row < contacts_.size()) {
          items << entryText(contacts_[row]);
        } else if (row - contacts_.size() < remote_.size()) {
          const RemoteContact &r = remote_[row - contacts_.size()];
          items << (r.name.isEmpty() ? r.address : r.name + " <" + r.address + ">");
        }
    } else {
      QList<QPair<int, int>> chosen;
      int folder = 0, id = 0;
      if (messages_.contains(mdi_.activeSubWindow())) {
        if (currentMessage(&folder, &id)) chosen << qMakePair(folder, id);
      } else if (view_) {
        for (int row : selectedRows()) chosen << qMakePair(view_->model->folder(), view_->model->id(row));
      }
      QSet<QString> have;
      for (const auto &one : chosen) {
        const QString box = folders[one.first].name;
        const bool sent = box == "Out" || box == "Sent";
        QStringList found;
        for (const char *name : sent ? QList<const char *>{"to", "cc", "bcc"}
                                     : QList<const char *>{"from"})
          found << listItems(header(one.first, one.second, name));
        for (const QString &item : found) {
          const QString key =
              (item.contains('<') ? item.section('<', 1).section('>', 0, 0) : item)
                  .trimmed()
                  .toLower();
          if (key.isEmpty() || have.contains(key)) continue;
          have << key;
          items << item;
        }
      }
    }
    if (items.isEmpty()) {
      say("Select messages, or entries in the Address Book, first");
      return;
    }
    Contact c;
    c.address = items.join(", ");
    if (items.size() == 1 && items[0].contains('@')) {
      // One person: the name apart, the nickname from it.
      const QString item = items[0];
      const QString address =
          item.contains('<') ? item.section('<', 1).section('>', 0, 0).trimmed() : item;
      QString name = item.contains('<') ? item.section('<', 0, 0).trimmed() : QString();
      if (name.startsWith('"') && name.endsWith('"') && name.size() > 1)
        name = name.mid(1, name.size() - 2);
      c.name = name;
      c.address = address;
      c.nickname = name.isEmpty() ? address.section('@', 0, 0) : name;
    }
    QString book = "Local";
    if (!contactDialog(&c, &book, true, "Make Address Book Entry", -1, true)) return;
    if (book != "Local") {
      const Account *b = bookNamed(book);
      if (b) runBooks(bookLine("P", *b, "", c.name, c.address));
      return;
    }
    const bool group = c.address.contains(',') || !c.address.contains('@');
    int at = nicknamed(c.nickname);
    if (at >= 0) {
      QMessageBox ask(QMessageBox::Question, "Make Address Book Entry",
                      "The nickname " + c.nickname + " is taken. Add these addresses "
                      "to it, or replace its addresses?",
                      QMessageBox::Cancel, &window_);
      QPushButton *add_to = ask.addButton("Add", QMessageBox::AcceptRole);
      QPushButton *replace = ask.addButton("Replace", QMessageBox::DestructiveRole);
      ask.exec();
      Contact &old = contacts_[at];
      if (ask.clickedButton() == add_to) {
        QStringList merged = listItems(old.address);
        for (const QString &item : listItems(c.address))
          if (!merged.contains(item, Qt::CaseInsensitive)) merged << item;
        old.address = merged.join(", ");
        old.recipient = old.recipient || c.recipient;
      } else if (ask.clickedButton() == replace) {
        const bool same = old.address.compare(c.address, Qt::CaseInsensitive) == 0;
        old.name = c.name;
        old.address = c.address;
        old.recipient = c.recipient;
        if (!same) {
          old.fingerprint.clear();
          old.verified = false;
        }
      } else {
        return;
      }
      if (old.address.contains(',')) {
        old.fingerprint.clear();
        old.verified = false;
      }
    } else {
      // One address already in the book, with its key: that entry gets the
      // nickname, not a twin.
      at = -1;
      for (int i = 0; i < contacts_.size() && !group; ++i)
        if (contacts_[i].nickname.isEmpty() &&
            contacts_[i].address.compare(c.address, Qt::CaseInsensitive) == 0)
          at = i;
      if (at >= 0) {
        contacts_[at].nickname = c.nickname;
        if (!c.name.isEmpty()) contacts_[at].name = c.name;
        contacts_[at].recipient = c.recipient;
      } else {
        contacts_ << c;
      }
    }
    saveBook();
    refreshBook();
    logf("address book: entry %s", qPrintable(entryLabel(c)));
    say("In the Address Book: " + entryLabel(c));
  }

  // A Recipient List submenu, filled each time it opens.
  void recipientMenu(QMenu *menu, std::function<void(int)> chosen) {
    QObject::connect(menu, &QMenu::aboutToShow, &window_, [this, menu, chosen] {
      menu->clear();
      loadBook();
      for (int i = 0; i < contacts_.size(); ++i)
        if (contacts_[i].recipient)
          add(menu, menuLabel(entryLabel(contacts_[i])), {}, [chosen, i] { chosen(i); });
      if (menu->isEmpty())
        menu->addAction("(none: Address Book, Add to Recipient List)")->setEnabled(false);
    });
  }

  // Edit > Insert Recipient: at the cursor of the message being written,
  // with a comma where one is needed; with Shift, the addresses themselves.
  void insertRecipient(int entry) {
    Composer *c = activeComposer();
    if (!c || entry < 0 || entry >= contacts_.size()) {
      say("Insert Recipient works in a message being written");
      return;
    }
    QString what = entryText(contacts_[entry]);
    if (QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)) {
      QStringList found;
      QString unknown;
      QSet<QString> seen;
      if (expandList(what, &found, &unknown, &seen)) what = found.join(", ");
    }
    QTextCursor cursor = c->text->textCursor();
    const QString before = cursor.block().text().left(cursor.positionInBlock()).trimmed();
    bool header = true;
    for (QTextBlock b = c->text->document()->begin(); b.isValid() && b != cursor.block();
         b = b.next())
      if (b.text().trimmed().isEmpty()) header = false;
    if (header && !before.isEmpty() && !before.endsWith(':') && !before.endsWith(','))
      what = ", " + what;
    cursor.insertText(what);
    c->text->setTextCursor(cursor);
  }

  // Special > Add as Recipient: the selected address or nickname.
  void addAsRecipient() {
    QString picked;
    QWidget *focus = QApplication::focusWidget();
    if (auto *plain = qobject_cast<QPlainTextEdit *>(focus))
      picked = plain->textCursor().selectedText();
    else if (auto *rich = qobject_cast<QTextEdit *>(focus))
      picked = rich->textCursor().selectedText();
    else if (auto *line = qobject_cast<QLineEdit *>(focus))
      picked = line->selectedText();
    else if (auto *view = dynamic_cast<HtmlView *>(focus))
      picked = view->selectedText();
    picked = picked.trimmed();
    if (picked.isEmpty()) {
      say("Select an address or a nickname first");
      return;
    }
    loadBook();
    int at = nicknamed(picked);
    if (at < 0 && !picked.contains('@')) {
      say("\"" + picked + "\" is not an address, nor a nickname");
      return;
    }
    if (at < 0) {
      const QString address = picked.contains('<')
                                  ? picked.section('<', 1).section('>', 0, 0).trimmed()
                                  : picked;
      QString name = picked.contains('<') ? picked.section('<', 0, 0).trimmed() : QString();
      if (name.startsWith('"') && name.endsWith('"') && name.size() > 1)
        name = name.mid(1, name.size() - 2);
      for (int i = 0; i < contacts_.size() && at < 0; ++i)
        if (contacts_[i].address.compare(address, Qt::CaseInsensitive) == 0) at = i;
      if (at < 0) {
        contacts_ << Contact{name, address, "", false};
        at = contacts_.size() - 1;
      }
    }
    contacts_[at].recipient = true;
    saveBook();
    refreshBook();
    say("On the Recipient List: " + entryLabel(contacts_[at]));
  }

  void buildMenus() {
    QMenuBar *bar = window_.menuBar();

    QMenu *file = bar->addMenu("&File");
    add(file, "&Check Mail", Qt::CTRL | Qt::Key_M, [this] { checkMail(); });
    add(file, "&Send Queued Messages", Qt::CTRL | Qt::Key_T,
        [this] { sendQueued(); });
    offline_action_ = add(file, "Work &Offline", {},
                          [this] { setOffline(offline_action_->isChecked()); });
    offline_action_->setCheckable(true);
    offline_action_->setChecked(offline_);
    file->addSeparator();
    add(file, "&New Text File", {}, [this] { openTextFile(QString()); });
    add(file, "Op&en File...", {}, [this] {
      const QString path = QFileDialog::getOpenFileName(&window_, "Open File");
      if (!path.isEmpty()) openTextFile(path);
    });
    add(file, "&Save", Qt::CTRL | Qt::Key_S, [this] { saveActive(); });
    add(file, "Save &As...", {}, [this] { saveAs(); });
    add(file, "Save As S&tationery...", {}, [this] { saveStationery(); });
    add(file, "&Import...", {}, [this] { importDialog(); });
    add(file, "Open Attac&hment...", {}, [this] { openAttachmentOfCurrent(); });
    add(file, "Print Set&up...", {}, [this] {
      QPageSetupDialog setup(&printer_, &window_);
      setup.exec();
    });
    add(file, "&Print...", Qt::CTRL | Qt::Key_P, [this] { printActive(); });
    add(file, "P&rint One", {}, [this] { printActive(false); });
    add(file, "Print Pre&view", {}, [this] { previewActive(); });
    file->addSeparator();
    add(file, "E&xit", Qt::CTRL | Qt::Key_Q, [this] { window_.close(); });

    QMenu *edit = bar->addMenu("&Edit");
    add(edit, "&Undo", Qt::CTRL | Qt::Key_Z, [] { editCommand("undo"); });
    add(edit, "&Redo", Qt::CTRL | Qt::SHIFT | Qt::Key_Z, [] { editCommand("redo"); });
    edit->addSeparator();
    add(edit, "Cu&t", Qt::CTRL | Qt::Key_X, [] { editCommand("cut"); });
    add(edit, "&Copy", Qt::CTRL | Qt::Key_C, [] { editCommand("copy"); });
    add(edit, "&Paste", Qt::CTRL | Qt::Key_V, [] { editCommand("paste"); });
    QMenu *special_paste = edit->addMenu("Paste Spec&ial");
    add(special_paste, "&Without Formatting", Qt::CTRL | Qt::SHIFT | Qt::Key_V,
        [this] { pasteSpecial(true); });
    add(special_paste, "As &Styled Text (HTML)", {}, [this] { pasteSpecial(false); });
    add(edit, "Cl&ear", {}, [this] { clearSelection(); });
    add(edit, "Select &All", Qt::CTRL | Qt::Key_A, [] { editCommand("selectAll"); });
    edit->addSeparator();
    QMenu *find = edit->addMenu("&Find");
    add(find, "Find &Text...", Qt::CTRL | Qt::Key_F, [this] { findText(); });
    add(find, "Find &Again", Qt::CTRL | Qt::Key_G, [this] { findAgain(); });
    add(find, "Find &Messages...", Qt::CTRL | Qt::SHIFT | Qt::Key_F,
        [this] { openFind(); });
    QMenu *saved = find->addMenu("Find Messages &Using");
    QObject::connect(saved, &QMenu::aboutToShow, &window_, [this, saved] { fillSavedSearches(saved); });
    find->addSeparator();
    add(find, "Search &Web", {}, [this] { searchWeb(); });
    add(find, "Search Mail&box", {}, [this] { searchHere(false); });
    add(find, "Search Mail&folder", {}, [this] { searchHere(true); });
    add(edit, "Paste As &Quotation", Qt::CTRL | Qt::Key_Apostrophe,
        [this] { pasteQuotation(); });
    add(edit, "&Wrap Selection", {}, [this] { wrapSelection(); });
    QMenu *text_menu = edit->addMenu("Te&xt");
    add(text_menu, "&Font...", {}, [this] { styleFont(); });
    QMenu *size_menu = text_menu->addMenu("&Size");
    for (int i = 0; i < 7; ++i)
      add(size_menu, styled::sizes[i].name, {}, [this, i] { styleSize(i); });
    text_menu->addSeparator();
    add(text_menu, "&Bold", Qt::CTRL | Qt::Key_B, [this] { styleCommand(styled::Bold); });
    add(text_menu, "&Italic", {}, [this] { styleCommand(styled::Italic); });
    add(text_menu, "&Underline", Qt::CTRL | Qt::Key_U,
        [this] { styleCommand(styled::Underline); });
    add(text_menu, "Stri&keout", {}, [this] { styleCommand(styled::Strikeout); });
    add(text_menu, "&Plain", {}, [this] { styleCommand(styled::Plain); });
    add(text_menu, "&Color...", {}, [this] { styleCommand(styled::Color); });
    add(text_menu, "Last Te&xt Color", {}, [this] { styleCommand(styled::LastColor); });
    add(text_menu, "&Typewriter", {}, [this] { styleCommand(styled::Typewriter); });
    text_menu->addSeparator();
    add(text_menu, "&Left", {}, [this] { styleCommand(styled::Left); });
    add(text_menu, "C&enter", {}, [this] { styleCommand(styled::Center); });
    add(text_menu, "&Right", {}, [this] { styleCommand(styled::Right); });
    add(text_menu, "Indent I&n", {}, [this] { styleCommand(styled::IndentIn); });
    add(text_menu, "Indent &Out", {}, [this] { styleCommand(styled::IndentOut); });
    add(text_menu, "Bulleted Lis&t", {}, [this] { styleCommand(styled::Bullets); });
    add(text_menu->addMenu("Mar&gins"), "&Normal", {}, [this] { styleCommand(styled::Margins); });
    add(text_menu, "Add &Quote Level", {}, [this] { styleCommand(styled::QuoteIn); });
    add(text_menu, "Remo&ve Quote Level", {}, [this] { styleCommand(styled::QuoteOut); });
    text_menu->addSeparator();
    add(text_menu, "Make &Hyperlink...", {}, [this] { styleCommand(styled::Link); });
    add(text_menu, "Horizontal Li&ne", {}, [this] { styleCommand(styled::Rule); });
    add(text_menu, "Cle&ar Formatting", {}, [this] { styleCommand(styled::Clear); });
    add(text_menu, "For&mat Painter", {}, [this] { formatPainter(); });
    QMenu *insert = edit->addMenu("I&nsert");
    QMenu *emoticons = insert->addMenu("&Emoticon");
    const QList<QPair<QString, QString>> faces = {
        {QString::fromUtf8("\U0001F642"), "Smile"},      {QString::fromUtf8("\U0001F600"), "Grin"},
        {QString::fromUtf8("\U0001F609"), "Wink"},       {QString::fromUtf8("\U0001F61B"), "Tongue"},
        {QString::fromUtf8("\U0001F622"), "Sad"},        {QString::fromUtf8("\U0001F620"), "Angry"},
        {QString::fromUtf8("\U0001F62E"), "Surprised"},  {QString::fromUtf8("\U0001F615"), "Confused"},
        {QString::fromUtf8("\U0001F44D"), "Thumbs Up"},  {QString::fromUtf8("\u2764\uFE0F"), "Heart"},
    };
    for (const auto &face : faces) {
      const QString glyph = face.first;
      add(emoticons, glyph + "  " + face.second, {}, [this, glyph] { insertText(glyph); });
    }
    recipientMenu(edit->addMenu("Insert &Recipient"),
                  [this](int i) { insertRecipient(i); });
    add(edit, "Finish Address &Book Entry", Qt::CTRL | Qt::Key_Comma,
        [this] { finishEntry(); });
    add(edit, "Check Spe&lling", Qt::CTRL | Qt::Key_6, [this] { checkSpelling(); });
    QMenu *sort = edit->addMenu("S&ort");
    const QList<QPair<QString, int>> sorts = {
        {"by &Status", Status},     {"by &Priority", Priority},
        {"by &Attachment", Attachment}, {"by &Label", Label},
        {"by S&ender", Who},        {"by &Date", Date},
        {"by Si&ze", Size},         {"by Su&bject", Subject},
        {"by &Junk Score", Junk},
    };
    for (const auto &entry : sorts) {
      const int column = entry.second;
      add(sort, "Sort " + entry.first, {}, [this, column] { sortBy(column); });
    }
    sort->addSeparator();
    add(sort, "&Group by Subject", {}, [this] { sortBy(Subject); });
    add(sort, "&Reverse Order", {}, [this] { reverseSort(); });

    mailbox_menu_ = bar->addMenu("&Mailbox");
    menu_in_ = add(mailbox_menu_, "&In", Qt::CTRL | Qt::Key_I, [this] { openIn(); });

    QMenu *message = bar->addMenu("Messa&ge");
    add(message, "&New Message", Qt::CTRL | Qt::Key_N,
        [this] { newMessage(); });
    reply_action_ = add(message, "&Reply", {}, [this] { reply(false); });
    reply_all_action_ = add(message, "Reply to &All", {}, [this] { reply(true); });
    applyReplyKeys();
    add(message, "&Forward", {}, [this] { forward(); });
    add(message, "Re&direct", {}, [this] { redirect(); });
    add(message, "Send A&gain", {}, [this] { sendAgain(); });
    recipientMenu(message->addMenu("New Message T&o"), [this](int i) {
      compose(entryText(contacts_[i]), "", "");
    });
    recipientMenu(message->addMenu("Forward To"),
                  [this](int i) { forward(entryText(contacts_[i])); });
    recipientMenu(message->addMenu("Redirect To"),
                  [this](int i) { redirect(entryText(contacts_[i])); });
    QMenu *new_with = message->addMenu("New Message &With");
    QMenu *reply_with = message->addMenu("Reply W&ith");
    QMenu *reply_all_with = message->addMenu("Reply to A&ll With");
    QObject::connect(reply_all_with, &QMenu::aboutToShow, &window_,
                     [this, reply_all_with] { fillStationery(reply_all_with, true, true); });
    QObject::connect(new_with, &QMenu::aboutToShow, &window_, [this, new_with] {
      fillStationery(new_with, false);
    });
    QObject::connect(reply_with, &QMenu::aboutToShow, &window_,
                     [this, reply_with] { fillStationery(reply_with, true); });
    add(message, "Change &Personality...", {}, [this] { changePersonality(); });
    add(message, "Attac&h File", Qt::CTRL | Qt::Key_H, [this] { attachFile(); });
    send_now_action_ = add(message, "Send &Immediately", {}, [this] { submit(true, true); });
    queue_action_ = add(message, "&Queue For Delivery", {}, [this] { submit(true, false); });
    applySendKeys();
    message->addSeparator();
    add(message, "&Delete", Qt::CTRL | Qt::Key_D, [this] { deleteSelected(); });
    add(message, "&Undelete", {}, [this] { undeleteSelected(); });
    add(message, "&Mood", {}, [this] { tellMood(); });
    add(message, "&Junk", Qt::CTRL | Qt::SHIFT | Qt::Key_J, [this] { junkSelected(true); });
    add(message, "&Not Junk", {}, [this] { junkSelected(false); });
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
      label_actions_ << add(label, menuLabel(label_names[value - 1]), {},
                            [this, value] { setLabel(value); });
    add(change, "&Star", {}, [this] { toggleStar(); });
    // Eudora's statuses: those of a message received, then those of one
    // written here, in Out; Set_Status refuses to cross from one to the other.
    QMenu *status = change->addMenu("&Status");
    add(status, "&Unread", {}, [this] { markSelected(false); });
    add(status, "&Read", {}, [this] { markSelected(true); });
    add(status, "R&eplied", {}, [this] { setStatus(2); });
    add(status, "&Forwarded", {}, [this] { setStatus(3); });
    status->addSeparator();
    add(status, "&Queued", {}, [this] { setStatus(4); });
    add(status, "U&nsendable", {}, [this] { setStatus(5); });
    add(status, "&Sent", {}, [this] { setStatus(6); });
    add(change, "&Queueing...", {}, [this] { changeQueueing(); });

    transfer_menu_ = bar->addMenu("&Transfer");
    fillFolderMenus();

    QMenu *special = bar->addMenu("&Special");
    add(special, "&Filter Messages", Qt::CTRL | Qt::Key_J,
        [this] { filterSelected(); });
    add(special, "&Add Sender's Key", {}, [this] { addSendersKey(false); });
    add(special, "&Look Up Sender's Key Online", {},
        [this] { addSendersKey(true); });
    add(special, "Make Address Book &Entry...", Qt::CTRL | Qt::Key_K,
        [this] { makeBookEntry(); });
    add(special, "Add as &Recipient", {}, [this] { addAsRecipient(); });
    recipientMenu(special->addMenu("Remove Rec&ipient"), [this](int i) {
      setRecipients({i}, false);
    });
    special->addSeparator();
    add(special, "&Empty Trash", {}, [this] { emptyTrash(); });
    add(special, "Purge &Messages", {}, [this] { purgeSelected(); });
    add(special, "&Compact Mailboxes", {}, [this] { compactMailboxes(); });
    special->addSeparator();
    add(special, "Change &Password...", {}, [this] { changePassword(); });
    add(special, "F&orget Passwords", {}, [this] { forgetPasswords(); });

    QMenu *tools = bar->addMenu("T&ools");
    add(tools, "&Mailboxes", {}, [this] { wazoo_.show("mailboxes"); });
    add(tools, "&Personalities", {}, [this] { openAccount(); });
    add(tools, "&Options...", {}, [this] { openOptions(); });
    add(tools, "&Task Status", {}, [this] { openTasks(); });
    add(tools, "Stat&istics", {}, [this] { openStatistics(); });
    add(tools, "Task &Errors", {}, [this] { openTaskErrors(); });
    QMenu *filters = tools->addMenu("&Filters");
    QAction *active = filters->addAction("&Active");
    active->setCheckable(true);
    active->setChecked(filing_on_);
    QObject::connect(active, &QAction::toggled, &window_, [this](bool on) {
      filing_on_ = on;
      QSettings("Hyades", "Hyades").setValue("filing/on", on);
      logf("filters by similarity: %s", on ? "on" : "off");
      say(on ? "Filters on: new mail goes where messages like it are"
             : "Filters off: new mail stays in In");
    });
    add(filters, "&Reorganize at Next Start...", {}, [this] { askReorganize(); });
    add(tools, "Filter &Report", {}, [this] { openReport(); });
    add(tools, "Link &History", {}, [this] {
      wazoo_.show("links");
      links_table_->setFocus();
    });
    add(tools, "File Bro&wser", {}, [this] { wazoo_.show("files"); });
    add(tools, "Statio&nery", {}, [this] { wazoo_.show("stationery"); });
    add(tools, "Si&gnatures", {}, [this] { wazoo_.show("signatures"); });
    add(tools, "&Signature: Standard...", {},
        [this] { editSignature("standard"); });
    add(tools, "Signature: A&lternate...", {},
        [this] { editSignature("alternate"); });
    add(tools, "Add Address&book...", {}, [this] { addAddressBook(); });
    add(tools, "S&ynchronize Addressbooks", {}, [this] { syncBooks(); });
    add(tools, "Remove Addressboo&k...", {}, [this] { removeAddressBook(); });
    add(tools, "&Address Book", Qt::CTRL | Qt::Key_L, [this] { openBook(); });

    QMenu *pgp = bar->addMenu("&PGP");
    add(pgp, "&Keys...", {}, [this] { openKeys(); });
    add(pgp, "&Generate Key Pair...", {}, [this] { generateKey(); });
    add(pgp, "&Import Key...", {}, [this] { importKeyFile(); });
    add(pgp, "E&xport Key...", {}, [this] { exportKey(); });
    pgp->addSeparator();
    add(pgp, "&Encrypt Message", {}, [this] { toggleCompose(true); });
    add(pgp, "&Sign Message", {}, [this] { toggleCompose(false); });
    pgp->addSeparator();
    add(pgp, "&Decrypt Message", {}, [this] { decryptCurrent(); });
    add(pgp, "&Verify Signature", {}, [this] { verifyCurrent(); });

    QMenu *themes = bar->addMenu("T&hemes");
    auto *theme_group = new QActionGroup(&window_);
    for (const QString &theme : QStyleFactory::keys()) {
      QAction *action = themes->addAction(theme);
      action->setCheckable(true);
      action->setChecked(
          theme.compare(QApplication::style()->name(), Qt::CaseInsensitive) ==
          0);
      theme_group->addAction(action);
      // Restyled after the menu is gone: a style changed under an open menu
      // left the popup invisible but still holding every key and click.
      QObject::connect(action, &QAction::triggered, &window_, [theme] {
        QTimer::singleShot(0, qApp, [theme] {
          if (applyTheme(theme)) saveTheme(theme);
        });
      });
    }
    themes->addSeparator();
    // Themes > Style Sheets: the .qss files under sheetsDir(), a submenu per
    // subfolder; None takes the sheet away.
    QMenu *sheets = themes->addMenu("&Style Sheets");
    QObject::connect(sheets, &QMenu::aboutToShow, &window_, [sheets] {
      sheets->clear();
      const QString chosen =
          QSettings("Hyades", "Hyades").value("stylesheet").toString();
      auto *group = new QActionGroup(sheets);
      const auto choice = [&](QMenu *in, const QString &label, const QString &relative) {
        QAction *action = in->addAction(menuLabel(label));
        action->setCheckable(true);
        action->setChecked(relative == chosen);
        group->addAction(action);
        QObject::connect(action, &QAction::triggered, sheets, [relative] {
          QTimer::singleShot(0, qApp, [relative] {
            if (!applySheet(relative)) return;
            QSettings("Hyades", "Hyades").setValue("stylesheet", relative);
          });
        });
      };
      choice(sheets, "None", QString());
      const QDir root(sheetsDir());
      QMap<QString, QMenu *> menus;  // a subfolder's path, and its menu
      QDirIterator it(root.path(), {"*.qss"}, QDir::Files, QDirIterator::Subdirectories);
      QStringList found;
      while (it.hasNext()) found << root.relativeFilePath(it.next());
      found.sort(Qt::CaseInsensitive);
      if (found.isEmpty()) {
        QAction *none = sheets->addAction("(no .qss files in " + sheetsDir() + ")");
        none->setEnabled(false);
      }
      for (const QString &relative : found) {
        QMenu *in = sheets;
        QString path;
        const QStringList parts = relative.split('/');
        for (int i = 0; i + 1 < parts.size(); ++i) {
          path += parts[i] + "/";
          if (!menus.contains(path))
            menus[path] = in->addMenu(menuLabel(QString(parts[i]).replace('_', ' ')));
          in = menus[path];
        }
        choice(in, QFileInfo(relative).completeBaseName().replace('_', ' '), relative);
      }
    });

    QMenu *windows = bar->addMenu("&Window");
    add(windows, "&Cascade", {}, [this] { mdi_.cascadeSubWindows(); });
    add(windows, "&Tile", {}, [this] { mdi_.tileSubWindows(); });
    add(windows, "Tile &Horizontal", {}, [this] { tileWindows(true); });
    add(windows, "Tile &Vertical", {}, [this] { tileWindows(false); });
    add(windows, "&Arrange Icons", {}, [this] { arrangeIcons(); });
    add(windows, "Send to &Back", {}, [this] {
      if (QMdiSubWindow *sub = mdi_.activeSubWindow()) {
        mdi_.activateNextSubWindow();
        sub->lower();
      }
    });
    add(windows, "Cl&ose", Qt::CTRL | Qt::Key_W,
        [this] { mdi_.closeActiveSubWindow(); });

    QMenu *help = bar->addMenu("&Help");
    add(help, "&Commands", Qt::Key_F1, [this] { showCommands(); });
    add(help, "&Tip of the Day", {}, [this] { tipOfTheDay(); });
    add(help, "&Report a Bug", {}, [this] {
      followLink("https://github.com/akamizi/hyades/issues/new");
    });
    add(help, "&Insert System Configuration", {}, [this] { insertSystemConfiguration(); });
    add(help, "&About Hyades", {}, [this] {
      QMessageBox about(&window_);
      about.setWindowTitle("About Hyades");
      const QPixmap art(iconPath("hyades.png"));
      if (!art.isNull())
        about.setIconPixmap(art.scaled(112, 112, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation));
      about.setText("<b>Hyades " HY_VERSION "</b>");
      about.setInformativeText(
          "A mail client in the manner of Eudora Pro for Windows, written in Ada and Qt.\n\n"
          "Original program: GrumpyDove, by Uriel Fanelli uriel@keinpfusch.net\n"
          "Thanks to Uriel Fanelli for GrumpyDove.\n"
          "https://git.keinpfusch.net/loweel/grumpydove.git");
      about.exec();
    });
  }

  void buildToolBar() {
    QToolBar *bar = window_.addToolBar("Main");
    main_bar_ = bar;
    bar->setMovable(false);
    bar->setIconSize(QSize(36, 36));
    struct Tool {
      int index;  // -1 is a separator
      const char *tip;
      std::function<void()> run;
    };
    auto later = [this](const char *what) {
      return [this, what] { notBuilt(what); };
    };
    // The order of Eudora's own main toolbar, in groups of 2, 4, 1, 3, 2, 5.
    const QList<Tool> tools = {
        {ToolTrash, "Delete (Ctrl+D)", [this] { deleteSelected(); }},
        {ToolJunk, "Junk (Ctrl+Shift+J)", [this] { junkSelected(true); }},
        {-1, "", {}},
        {ToolIn, "In (Ctrl+I)", [this] { openIn(); }},
        {ToolOut, "Out", [this] { openNamed("Out"); }},
        {ToolCheck, "Check Mail (Ctrl+M)", [this] { checkMail(); }},
        {ToolSend, "Send Queued Messages (Ctrl+T)", [this] { sendQueued(); }},
        {-1, "", {}},
        {ToolNew, "New Message (Ctrl+N)", [this] { newMessage(); }},
        {-1, "", {}},
        {ToolReply, "Reply (Ctrl+R)", [this] { reply(false); }},
        {ToolReplyAll, "Reply to All", [this] { reply(true); }},
        {ToolForward, "Forward", [this] { forward(); }},
        {-1, "", {}},
        {ToolPrevious, "Previous Message", [this] { step(-1); }},
        {ToolNext, "Next Message", [this] { step(1); }},
        {-1, "", {}},
        {ToolAttach, "Attach File (Ctrl+H)", [this] { attachFile(); }},
        {ToolFind, "Find (Ctrl+F)", [this] { findText(); }},
        {ToolBook, "Address Book (Ctrl+L)", [this] { openBook(); }},
        {ToolPrint, "Print (Ctrl+P)", [this] { printActive(); }},
        {ToolHelp, "Help (F1)", [this] { showCommands(); }},
    };
    for (const Tool &tool : tools) {
      if (tool.index < 0) {
        bar->addSeparator();
        continue;
      }
      QAction *action = bar->addAction(icons->large(tool.index, 36), tool.tip);
      tool_actions_ << qMakePair(action, tool.index);
      auto run = tool.run;
      const QString tip = tool.tip;
      QObject::connect(action, &QAction::triggered, &window_, [run, tip] {
        logf("toolbar: %s", qPrintable(tip));
        run();
      });
    }
    // At the right end, apart from Eudora's buttons: Options.
    auto *push = new QWidget;
    push->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(push);
    QAction *gear = bar->addAction(
        QIcon(QCoreApplication::applicationDirPath() + "/../icons/Gear.png"), "Options");
    QObject::connect(gear, &QAction::triggered, &window_, [this] {
      logf("toolbar: Options");
      openOptions();
    });
  }

  // Every message of a mailbox filed by similarity, as Filter Messages does
  // for the ones selected. Its moves can be undone from Filter Report.
  void filterFolder(int folder) {
    long total = 0;
    const int rows = cb_.open(folder, &total);
    QList<QPair<int, int>> all;
    for (int row = 0; row < rows; ++row) all << qMakePair(folder, cb_.id_of(folder, row));
    if (all.isEmpty()) {
      say("No messages in " + folders[folder].name);
      return;
    }
    fileMail(all, true);
  }

  // A change to a mailbox on the server. It appears here when that is done;
  // the worker reports through the same lines as a check.
  // Offline nothing reaches the network unless the user says so, for once:
  // the operation and whatever follows it in the next two minutes (p. 93).
  bool online(const QString &what, bool ask = true) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!offline_ || now < grace_) return true;
    if (!ask) return false;
    if (QMessageBox::question(&window_, "Working Offline",
                              "Hyades is working offline.\nConnect for " +
                                  what + "?") != QMessageBox::Yes) {
      say("Offline: " + what + " not done");
      return false;
    }
    grace_ = now + 2 * 60 * 1000;
    logf("offline: connected once for %s", qPrintable(what));
    return true;
  }

  void setOffline(bool on) {
    offline_ = on;
    grace_ = 0;
    QSettings("Hyades", "Hyades").setValue("offline", on);
    offline_label_->setVisible(on);
    if (offline_action_) offline_action_->setChecked(on);
    logf("work offline: %d", int(on));
    say(on ? "Working offline" : "Working online");
  }

  // ------- Options, as Eudora 7's manual, pp. 289-340 -------

  void loadOptions() {
    const QSettings o("Hyades", "Hyades");
    offline_ = o.value("offline", false).toBool();
    immediate_ = o.value("immediate", false).toBool();
    send_on_check_ = o.value("sendoncheck", false).toBool();
    auto_images_ = o.value("autoimages", false).toBool();
    show_toolbar_ = o.value("toolbar", true).toBool();
    show_status_ = o.value("statusbar", true).toBool();
    large_buttons_ = o.value("largebuttons", true).toBool();
    message_font_ = o.value("font", "").toString();
    notify_ = o.value("notify", true).toBool();
    alert_ = o.value("alert", false).toBool();
    open_new_ = o.value("opennew", false).toBool();
    filter_report_ = o.value("filterreport", true).toBool();
    task_front_ = o.value("taskfront", true).toBool();
    mood_warn_ = qBound(0, o.value("mood/warn", 2).toInt(), 3);
    boss_list_ = o.value("boss/list").toString();
    boss_outside_ = o.value("boss/outside").toString();
    boss_inside_ = o.value("boss/inside").toString();
    boss_warn_outside_ = o.value("boss/warnoutside", false).toBool();
    boss_warn_inside_ = o.value("boss/warninside", false).toBool();
    boss_many_ = o.value("boss/many", 0).toInt();
    boss_reply_all_ = o.value("boss/replyall", false).toBool();
    warn_unread_ = o.value("warn/unread", true).toBool();
    warn_queued_ = o.value("warn/queued", true).toBool();
    warn_trash_ = o.value("warn/trash", true).toBool();
    trash_read_ = o.value("view/trashread", true).toBool();
    warn_subject_ = o.value("warn/subject", true).toBool();
    warn_quit_ = o.value("warn/quit", true).toBool();
    wrap_ = o.value("compose/wrap", true).toBool();
    fmt_bar_ = o.value("styled/toolbar", true).toBool();
    styled_ask_ = o.value("styled/ask", false).toBool();
    sig_styles_ = o.value("styled/signature", true).toBool();
    styled_send_ = qBound(0, o.value("styled/send", 0).toInt(), 2);
    keep_copies_ = o.value("compose/keepcopies", true).toBool();
    use_qp_ = o.value("compose/qp", true).toBool();
    tabs_ = o.value("compose/tabs", true).toBool();
    show_sig_ = o.value("compose/showsignature", false).toBool();
    default_stationery_ = o.value("compose/stationery", "").toString();
    default_sig_ = o.value("compose/signature", "Standard").toString();
    ctrl_r_all_ = o.value("reply/ctrlrall", false).toBool();
    copy_priority_ = o.value("reply/priority", false).toBool();
    fcc_ = o.value("reply/fcc", false).toBool();
    reply_sig_ = o.value("reply/signature", true).toBool();
    quote_selected_ = o.value("reply/selected", false).toBool();
    multi_reply_ = o.value("reply/multiple", false).toBool();
    include_self_ = o.value("reply/self", false).toBool();
    to_into_cc_ = o.value("reply/tocc", false).toBool();
    win_width_ = o.value("view/width", 80).toInt();
    win_height_ = o.value("view/height", 20).toInt();
    preview_ = o.value("view/preview", false).toBool();
    concentrate_ = o.value("view/concentrate", false).toBool();
    preview_secs_ = o.value("view/previewread", 2).toInt();
    open_next_ = o.value("view/opennext", false).toBool();
    zoom_ = o.value("view/zoom", false).toBool();
    for (int column = 0; column < Columns; ++column)
      column_shown_[column] = o.value(QString("box/column%1").arg(column), true).toBool();
    grid_ = o.value("box/lines", false).toBool();
    count_selected_ = o.value("box/countselected", false).toBool();
    close_with_box_ = o.value("box/closemessages", false).toBool();
    fumlub_ = o.value("box/fumlub", false).toBool();
    drag_transfer_ = o.value("box/dragtransfer", true).toBool();
    drag_select_ = o.value("box/dragselect", true).toBool();
    show_unsubscribed_ = o.value("box/unsubscribed", true).toBool();
    junk_on_ = o.value("junk/on", false).toBool();
    filing_on_ = o.value("filing/on", true).toBool();
    // A score of the map, not bogofilter's spamicity: "junk/cutoff" is no
    // longer read.
    junk_cutoff_ = qBound(1, o.value("junk/threshold", 90).toInt(), 100);
    junk_book_ = o.value("junk/book", true).toBool();
    junk_add_ = o.value("junk/add", false).toBool();
    uuencode_ = o.value("attach/uuencode", false).toBool();
    attach_dir_ = o.value("attach/dir", QDir::homePath() + "/Downloads/Hyades").toString();
    text_in_body_ = o.value("attach/textbody", false).toBool();
    delete_saved_ = o.value("attach/deletesaved", false).toBool();
    complete_history_ = o.value("complete/history", true).toBool();
    complete_book_ = o.value("complete/book", true).toBool();
    list_only_ = o.value("complete/listonly", false).toBool();
    complete_dropdown_ = o.value("complete/dropdown", true).toBool();
    complete_alpha_ = o.value("complete/alpha", false).toBool();
    complete_replied_ = o.value("complete/replied", true).toBool();
    complete_delay_ = o.value("complete/delay", 300).toInt();
    history_max_ = o.value("complete/max", 200).toInt();
    loadDateDisplay();
    smime_ = o.value("pgp/smime", false).toBool();
    encrypt_default_ = o.value("pgp/encrypt", false).toBool();
    sign_default_ = o.value("pgp/sign", false).toBool();
    encrypt_self_ = o.value("pgp/self", true).toBool();
    signer_ = o.value("pgp/signer", "").toString();
    keyserver_ = o.value("pgp/keyserver", "").toString();
    spelling.dictionary = o.value("spell/dictionary", "").toString();
    spelling.capitalized = o.value("spell/capitalized", false).toBool();
    spelling.all_caps = o.value("spell/allcaps", true).toBool();
    spelling.numbers = o.value("spell/numbers", true).toBool();
    spelling.mixed = o.value("spell/mixed", true).toBool();
    spelling.doubled = o.value("spell/doubled", true).toBool();
    spelling.suggest = o.value("spell/suggest", true).toBool();
    spelling.automatic = o.value("spell/automatic", true).toBool();
    spelling.original = o.value("spell/original", true).toBool();
    spelling.warn = o.value("spell/warn", false).toBool();
    loadLabels();
    updateTrash();
  }

  void applyDisplay() {
    if (main_bar_) {
      main_bar_->setVisible(show_toolbar_);
      const int size = large_buttons_ ? 36 : 16;
      main_bar_->setIconSize(QSize(size, size));
      for (const auto &tool : tool_actions_)
        tool.first->setIcon(large_buttons_ ? icons->large(tool.second, size)
                                           : icons->small(tool.second));
    }
    window_.statusBar()->setVisible(show_status_);
  }

  // Ctrl+E does what the composition window's button does by default.
  void applySendKeys() {
    if (!send_now_action_ || !queue_action_) return;
    send_now_action_->setShortcut(immediate_ ? QKeySequence(Qt::CTRL | Qt::Key_E)
                                             : QKeySequence());
    queue_action_->setShortcut(immediate_ ? QKeySequence()
                                          : QKeySequence(Qt::CTRL | Qt::Key_E));
  }

  int queuedCount() {
    const int out = folderNamed("Out");
    long total_k = 0;
    const int rows = out < 0 ? 0 : cb_.open(out, &total_k);
    int queued = 0;
    char buf[16];
    for (int row = 0; row < rows; ++row) {
      const int n = cb_.cell(out, row, Status, buf, sizeof buf);
      if (n == 1 && buf[0] == 'Q') ++queued;
    }
    return queued;
  }

  bool mayQuit() {
    if (!warn_quit_) return true;
    const int queued = queuedCount();
    return queued == 0 ||
           QMessageBox::question(&window_, "Exit",
                                 QString("%1 messages are queued to be sent. "
                                         "Exit anyway?").arg(queued)) ==
               QMessageBox::Yes;
  }

  void openOptions() {
    unlock([this](bool) {
      if (unlocking_) return;
      if (QFile::exists(accountPath()) && !account_ready_) return;
      account_ready_ = true;
      showOptions();
    });
  }

  static bool sameAccount(const Account &a, const Account &b) {
    return a.name == b.name && a.from == b.from && a.host == b.host &&
           a.user == b.user && a.password == b.password &&
           a.smtp_user == b.smtp_user && a.smtp_password == b.smtp_password &&
           a.port == b.port && a.security == b.security &&
           a.authenticate == b.authenticate && a.incoming == b.incoming &&
           a.incoming_security == b.incoming_security && a.every == b.every &&
           a.last == b.last;
  }

  // Getting Started, Checking Mail and Sending Mail are the dominant
  // personality's, as in Eudora; the others are this program's own.
  void showOptions() {
    QDialog dialog(&window_);
    dialog.setWindowTitle("Options");
    dialog.resize(640, 460);
    auto *outer = new QVBoxLayout(&dialog);
    auto *middle = new QHBoxLayout;
    outer->addLayout(middle);
    auto *list = new QListWidget;
    list->setFixedWidth(170);
    auto *pages = new QStackedWidget;
    middle->addWidget(list);
    middle->addWidget(pages, 1);
    QObject::connect(list, &QListWidget::currentRowChanged, pages,
                     &QStackedWidget::setCurrentIndex);
    const auto page = [list, pages](const QString &title, const QString &about) {
      auto *w = new QWidget;
      auto *v = new QVBoxLayout(w);
      auto *head = new QLabel("<b>" + title + "</b><br>" + about);
      head->setWordWrap(true);
      v->addWidget(head);
      auto *form = new QFormLayout;
      v->addLayout(form);
      v->addStretch();
      list->addItem(title);
      pages->addWidget(w);
      return form;
    };
    const auto check = [](QFormLayout *form, const QString &text, bool on) {
      auto *box = new QCheckBox(text);
      box->setChecked(on);
      form->addRow(box);
      return box;
    };

    const bool have = !accounts_.isEmpty();
    const Account before = have ? accounts_[0] : Account{};
    Account a = before;
    const QString address = addressOf(a.from);
    const int open = a.from.indexOf('<');
    QString real = open < 0 ? QString() : a.from.left(open).trimmed();
    if (real.startsWith('"') && real.endsWith('"') && real.size() >= 2)
      real = real.mid(1, real.size() - 2);

    QFormLayout *f = page("Getting Started",
                          "Your dominant personality: who you are and where your mail is.");
    auto *real_name = new QLineEdit(real);
    auto *email = new QLineEdit(address);
    auto *incoming = new QLineEdit(a.incoming);
    auto *user = new QLineEdit(a.user);
    auto *password = new QLineEdit(a.password);
    password->setEchoMode(QLineEdit::Password);
    f->addRow("Real name:", real_name);
    f->addRow("Email address:", email);
    f->addRow("Mail Server (Incoming):", incoming);
    f->addRow("User Name:", user);
    f->addRow("Password:", password);

    f = page("Checking Mail", "When and how mail is checked.");
    auto *every = new QSpinBox;
    every->setRange(0, 1440);
    every->setValue(a.every);
    every->setSpecialValueText("Never");
    every->setSuffix(" minutes");
    auto *last = new QSpinBox;
    last->setRange(0, 1000000);
    last->setValue(a.last);
    last->setSpecialValueText("All");
    auto *in_security = new QComboBox;
    in_security->addItems({"STARTTLS (port 143)", "SSL/TLS (port 993)"});
    in_security->setCurrentIndex(a.incoming_security == 2 ? 1 : 0);
    f->addRow("Check for mail every:", every);
    f->addRow("Messages kept in each mailbox:", last);
    auto *protocol_row = new QFormLayout;  // its SMTP rows come on a later page
    f->addRow(protocol_row);
    f->addRow("Encryption:", in_security);
    QCheckBox *on_check = check(f, "Send on check", send_on_check_);
    QCheckBox *offline = check(f, "Offline", offline_);

    f = page("Sending Mail", "Where and how your mail goes out.");
    const SmtpRows smtp = smtpRows(f, a);
    QComboBox *protocol = protocolBox(a, in_security, incoming, smtpWidgets(smtp));
    protocol_row->addRow("Configuration:", protocol);
    QCheckBox *immediate = check(f, "Immediate send", immediate_);

    f = page("Composing Mail", "What new messages start with, and how they go out.");
    auto *stationery = new QComboBox;
    stationery->addItem("<No Default>");
    stationery->addItems(QDir(dataPath("stationery")).entryList(QDir::Files, QDir::Name));
    if (!default_stationery_.isEmpty()) stationery->setCurrentText(default_stationery_);
    auto *default_sig = new QComboBox;
    default_sig->addItems(signatureNames() << "None");
    default_sig->setCurrentText(default_sig_);
    f->addRow("Default Stationery:", stationery);
    f->addRow("Default signature:", default_sig);
    QCheckBox *c_wrap = check(f, "Word wrap", wrap_);
    QCheckBox *c_keep = check(f, "Keep copies", keep_copies_);
    QCheckBox *c_qp = check(f, "May use quoted-printable", use_qp_);
    QCheckBox *c_tabs = check(f, "Tabs in body of message", tabs_);
    QCheckBox *c_sig = check(f, "Show signature while composing", show_sig_);

    f = page("Styled Text", "Fonts, sizes, colours and the like in the messages you write, "
                            "sent as HTML.");
    QCheckBox *st_bar = check(f, "Show formatting toolbar", fmt_bar_);
    auto *st_send = new QComboBox;
    st_send->addItems({"Send plain and styled version in message", "Send styled text only",
                       "Send plain text only"});
    st_send->setCurrentIndex(styled_send_);
    f->addRow("When sending mail with styled text:", st_send);
    QCheckBox *st_ask = check(f, "Ask me each time", styled_ask_);
    QCheckBox *st_sig = check(f, "When the body has no styles, but the signature has: "
                                 "send the signature with styles", sig_styles_);

    f = page("Replying", "How replies are made.");
    QCheckBox *r_ctrl = check(f, "Map Ctrl+R to \u201cReply to All\u201d", ctrl_r_all_);
    QCheckBox *r_prio = check(f, "Copy original\u2019s priority to reply", copy_priority_);
    QCheckBox *r_fcc = check(f, "Automatically Fcc to original mailbox", fcc_);
    QCheckBox *r_sig = check(f, "Include signature on reply", reply_sig_);
    QCheckBox *r_sel = check(f, "Quote only the selected text", quote_selected_);
    QCheckBox *r_multi =
        check(f, "Generate multiple messages on Reply to multiple messages", multi_reply_);
    f->addRow(new QLabel("When replying to all:"));
    QCheckBox *r_self = check(f, "Include yourself", include_self_);
    QCheckBox *r_cc = check(f, "Put original To: recipients in Cc: field", to_into_cc_);

    f = page("Attachments", "How files go out, and where the ones received are saved.");
    auto *a_method = new QComboBox;
    a_method->addItems({"MIME", "Uuencode"});
    a_method->setCurrentIndex(uuencode_ ? 1 : 0);
    f->addRow("Encoding method:", a_method);
    auto *a_dir = new QPushButton(attach_dir_);
    QObject::connect(a_dir, &QPushButton::clicked, &dialog, [&dialog, a_dir] {
      const QString chosen = QFileDialog::getExistingDirectory(&dialog, "Attachment Directory",
                                                               a_dir->text());
      if (!chosen.isEmpty()) a_dir->setText(chosen);
    });
    f->addRow("Attachment directory:", a_dir);
    QCheckBox *a_body = check(f, "Put text attachments in body of message", text_in_body_);
    QCheckBox *a_delete =
        check(f, "Delete attachments when emptying Trash", delete_saved_);

    f = page("Fonts", "The font of messages, read and written; for windows opened next.");
    auto *family = new QFontComboBox;
    auto *size = new QSpinBox;
    size->setRange(6, 48);
    const QFont current = sheetFont();
    family->setCurrentFont(current);
    size->setValue(current.pointSize() > 0 ? current.pointSize() : 10);
    const QString shown_family = family->currentFont().family();
    const int shown_size = size->value();
    f->addRow("Message font:", family);
    f->addRow("Size:", size);

    f = page("Display", "What the windows show.");
    QCheckBox *toolbar = check(f, "Show toolbar", show_toolbar_);
    QCheckBox *status = check(f, "Show status bar", show_status_);
    QCheckBox *large = check(f, "Show large buttons", large_buttons_);
    QCheckBox *graphics = check(f, "Automatically download HTML graphics", auto_images_);

    f = page("Viewing Mail", "Message windows and the preview pane.");
    auto *v_width = new QSpinBox;
    v_width->setRange(30, 300);
    v_width->setValue(win_width_);
    v_width->setSuffix(" characters");
    auto *v_height = new QSpinBox;
    v_height->setRange(5, 200);
    v_height->setValue(win_height_);
    v_height->setSuffix(" lines");
    f->addRow("Message window width:", v_width);
    f->addRow("Message window height:", v_height);
    QCheckBox *v_preview = check(f, "Show message preview pane", preview_);
    QCheckBox *v_concentrate =
        check(f, "Content Concentrator in the preview: quotations and signatures as one line",
              concentrate_);
    auto *v_read = new QSpinBox;
    v_read->setRange(0, 3600);
    v_read->setValue(preview_secs_);
    v_read->setSpecialValueText("Never");
    v_read->setSuffix(" seconds");
    f->addRow("Mark previewed messages as read after:", v_read);
    QCheckBox *v_next = check(f, "Automatically open next message", open_next_);
    QCheckBox *v_zoom = check(f, "Zoom windows when opening", zoom_);
    QCheckBox *v_trash_read =
        check(f, "Mark messages moved to Trash as read", trash_read_);

    f = page("Mailboxes", "Mailbox windows.");
    f->addRow(new QLabel("Show Mailbox Columns:"));
    static const char *const column_names[Columns] = {
        "Status", "Star", "Priority", "Attachment", "Label", "Sender", "Date", "Size",
        "Subject", "Junk"};
    QList<QCheckBox *> columns;
    for (int column = 0; column < Columns; ++column)
      columns << check(f, column_names[column], column_shown_[column]);
    QCheckBox *b_lines = check(f, "Show mailbox lines", grid_);
    QCheckBox *b_count =
        check(f, "Show count of selected messages in Size box", count_selected_);
    QCheckBox *b_close = check(f, "Close messages with mailbox", close_with_box_);
    QCheckBox *b_fumlub = check(f, "Select newly inserted messages (FUMLUB)", fumlub_);
    f->addRow(new QLabel("When dragging in a mailbox:"));
    QCheckBox *b_drag = check(f, "Allow drag and drop transfers", drag_transfer_);
    QCheckBox *b_select = check(f, "Allow drag-select of messages", drag_select_);
    QCheckBox *b_unsub = check(f, "Show unsubscribed IMAP mailboxes", show_unsubscribed_);

    f = page("Junk Mail",
             "Each account's map learns its junk mailbox as one more of its mailboxes. "
             "A message's junk score is over 50 when the map takes it for junk, "
             "the surer the higher.");
    QCheckBox *j_on = check(f, "Automatically place junk in the account's junk mailbox",
                            junk_on_);
    auto *j_cut = new QSpinBox;
    j_cut->setRange(1, 100);
    j_cut->setValue(junk_cutoff_);
    f->addRow("Junk threshold (a score this high is junk):", j_cut);
    QCheckBox *j_book =
        check(f, "Mail isn't junk if the sender is in an address book", junk_book_);
    QCheckBox *j_add =
        check(f, "Put Not Junk-ed senders in the address book", junk_add_);

    f = page("Spell Checking", "Hunspell, with the dictionaries installed on this system.");
    auto *sp_dict = new QComboBox;
    sp_dict->addItem("(the system's language)");
    sp_dict->addItems(dictionaries());
    if (!spelling.dictionary.isEmpty()) sp_dict->setCurrentText(spelling.dictionary);
    f->addRow("Dictionary:", sp_dict);
    QCheckBox *sp_cap = check(f, "Ignore capitalized words", spelling.capitalized);
    QCheckBox *sp_caps = check(f, "Ignore words with all capitals", spelling.all_caps);
    QCheckBox *sp_num = check(f, "Ignore words with numbers", spelling.numbers);
    QCheckBox *sp_mixed = check(f, "Ignore words with mixed case", spelling.mixed);
    QCheckBox *sp_double = check(f, "Report doubled words", spelling.doubled);
    QCheckBox *sp_suggest = check(f, "Suggest words", spelling.suggest);
    auto *sp_auto = new QRadioButton("Automatically as you type");
    auto *sp_asked = new QRadioButton("Only when requested");
    (spelling.automatic ? sp_auto : sp_asked)->setChecked(true);
    auto *sp_when = new QButtonGroup(&dialog);
    sp_when->addButton(sp_auto);
    sp_when->addButton(sp_asked);
    f->addRow("Check spelling:", sp_auto);
    f->addRow("", sp_asked);
    QCheckBox *sp_orig = check(f, "Ignore original text", spelling.original);
    QCheckBox *sp_warn =
        check(f, "Warn me when sending/queueing message with misspellings", spelling.warn);

    f = page("Auto-Completion", "Names offered on the To, Cc and Bcc lines.");
    QCheckBox *ac_history = check(f, "History File", complete_history_);
    QCheckBox *ac_book = check(f, "Address Book", complete_book_);
    QCheckBox *ac_list = check(f, "Don\u2019t auto-complete, just list matches", list_only_);
    QCheckBox *ac_drop = check(f, "Use drop down list for completion choices", complete_dropdown_);
    QCheckBox *ac_alpha = check(f, "Names should appear in alphabetical order", complete_alpha_);
    QCheckBox *ac_replied = check(f, "Add the from lines of replied-to messages", complete_replied_);
    auto *ac_delay = new QSpinBox;
    ac_delay->setRange(0, 5000);
    ac_delay->setValue(complete_delay_);
    ac_delay->setSuffix(" ms");
    auto *ac_max = new QSpinBox;
    ac_max->setRange(1, 100000);
    ac_max->setValue(history_max_);
    f->addRow("Time to wait before the list:", ac_delay);
    f->addRow("Maximum entries kept in history:", ac_max);

    f = page("Date Display", "How the Date column shows a message's date.");
    auto *d_sender = new QRadioButton("Sender\u2019s timezone");
    auto *d_local = new QRadioButton("Local timezone");
    (date_display.local ? d_local : d_sender)->setChecked(true);
    auto *zones = new QButtonGroup(&dialog);
    zones->addButton(d_sender);
    zones->addButton(d_local);
    f->addRow("Display dates using:", d_sender);
    f->addRow("", d_local);
    auto *d_fixed = new QRadioButton("Fixed");
    auto *d_aged = new QRadioButton("Age-sensitive");
    (date_display.aged ? d_aged : d_fixed)->setChecked(true);
    auto *kinds = new QButtonGroup(&dialog);
    kinds->addButton(d_fixed);
    kinds->addButton(d_aged);
    auto *d_fixed_text = new QLineEdit(date_display.fixed);
    auto *d_recent = new QLineEdit(date_display.recent);
    auto *d_old = new QLineEdit(date_display.old);
    auto *d_ancient = new QLineEdit(date_display.ancient);
    auto *d_hours_old = new QSpinBox;
    d_hours_old->setRange(1, 100000);
    d_hours_old->setValue(date_display.hours_old);
    auto *d_hours_ancient = new QSpinBox;
    d_hours_ancient->setRange(1, 1000000);
    d_hours_ancient->setValue(date_display.hours_ancient);
    f->addRow(d_fixed, d_fixed_text);
    f->addRow(d_aged, new QLabel);
    f->addRow("RECENT format:", d_recent);
    f->addRow("Hours to be OLD:", d_hours_old);
    f->addRow("OLD format:", d_old);
    f->addRow("Hours to be ANCIENT:", d_hours_ancient);
    f->addRow("ANCIENT format:", d_ancient);
    f->addRow(new QLabel("%1 Time (HH:mm)   %2 Date (yyyy/MM/dd)   %3 Day of the week   %4 Time zone"));

    f = page("PGP", "Signing and encrypting: OpenPGP, or S/MIME with X.509 certificates.");
    auto *pg_openpgp = new QRadioButton("OpenPGP");
    auto *pg_smime = new QRadioButton("S/MIME (gpgsm)");
    (smime_ ? pg_smime : pg_openpgp)->setChecked(true);
    auto *pg_kind = new QButtonGroup(&dialog);
    pg_kind->addButton(pg_openpgp);
    pg_kind->addButton(pg_smime);
    f->addRow("Sign and encrypt with:", pg_openpgp);
    f->addRow("", pg_smime);
    QCheckBox *pg_enc = check(f, "Encrypt new messages", encrypt_default_);
    QCheckBox *pg_sign = check(f, "Sign new messages", sign_default_);
    QCheckBox *pg_self = check(f, "Encrypt to myself too, to read what I sent", encrypt_self_);
    auto *pg_signer = new QComboBox;
    pg_signer->addItem("The key or certificate of my address", QString());
    {
      std::string error;
      for (const PgpKey &k : pgp_keys(&error))
        if (k.secret)
          pg_signer->addItem(QString("%1 %2 <%3> %4")
                                 .arg(k.x509 ? "[X.509]" : "[OpenPGP]")
                                 .arg(QString::fromStdString(k.name))
                                 .arg(QString::fromStdString(k.email))
                                 .arg(QString::fromStdString(k.fingerprint).right(16)),
                             QString::fromStdString(k.fingerprint));
      const int at = pg_signer->findData(signer_);
      if (at > 0) pg_signer->setCurrentIndex(at);
    }
    f->addRow("Sign as:", pg_signer);
    auto *pg_server = new QComboBox;
    pg_server->setEditable(true);
    pg_server->addItem("");
    pg_server->addItem("hkps://keys.openpgp.org");
    pg_server->addItem("hkps://keyserver.ubuntu.com");
    pg_server->setCurrentText(keyserver_);
    pg_server->lineEdit()->setPlaceholderText("none: the sender's own domain (WKD) only");
    f->addRow("Key server, for Look Up Sender's Key Online:", pg_server);
    f->addRow(new QLabel("Received S/MIME messages are read either way, if gpgsm is installed."));

    f = page("Labels", "Click a number to change its colour.");
    QList<QLineEdit *> names;
    QList<QColor> colors = label_colors;
    for (int i = 0; i < 7; ++i) {
      auto *swatch = new QPushButton(QString::number(i + 1));
      swatch->setFixedWidth(40);
      const auto paint = [swatch](const QColor &c) {
        swatch->setStyleSheet(QString("background:%1;color:white").arg(c.name()));
      };
      paint(colors[i]);
      QObject::connect(swatch, &QPushButton::clicked, &dialog,
                       [&dialog, &colors, i, paint] {
        const QColor c = QColorDialog::getColor(colors[i], &dialog, "Label Colour");
        if (c.isValid()) {
          colors[i] = c;
          paint(c);
        }
      });
      auto *name = new QLineEdit(label_names[i]);
      names << name;
      f->addRow(swatch, name);
    }

    f = page("Getting Attention", "What happens when new mail arrives.");
    QCheckBox *notify = check(f, "Show a desktop notification", notify_);
    QCheckBox *alert = check(f, "Use an alert dialog box", alert_);
    QCheckBox *open_box = check(f, "Open mailbox", open_new_);
    QCheckBox *report = check(f, "Generate filter report", filter_report_);

    f = page("MoodWatch", "How a message you write may be read, as Eudora's MoodWatch.");
    auto *m_warn = new QComboBox;
    m_warn->addItems({"Never", "At any heat (1 of 3)", "When heated (2 of 3)", "Only a flame (3 of 3)"});
    m_warn->setCurrentIndex(mood_warn_);
    f->addRow("Ask before queueing:", m_warn);
    f->addRow(new QLabel("Words that wound, in English and Italian, and shouting:\n"
                         "capitals and runs of !. Quoted lines and the signature\n"
                         "do not count. Message > Mood tells it for any message."));

    f = page("BossWatch", "Warnings before a message is queued, as Eudora's BossWatch.");
    auto *b_list = new QLineEdit(boss_list_);
    b_list->setPlaceholderText("boss@example.com, chief@example.com");
    f->addRow("BossWatch list:", b_list);
    QCheckBox *b_outside = check(f, "Warn when addressing outside these domains:", boss_warn_outside_);
    auto *b_out_list = new QLineEdit(boss_outside_);
    b_out_list->setPlaceholderText("example.com, example.org");
    f->addRow("", b_out_list);
    QCheckBox *b_inside = check(f, "Warn when addressing inside these domains:", boss_warn_inside_);
    auto *b_in_list = new QLineEdit(boss_inside_);
    f->addRow("", b_in_list);
    auto *b_many = new QSpinBox;
    b_many->setRange(0, 1000);
    b_many->setSpecialValueText("Never");
    b_many->setValue(boss_many_);
    f->addRow("Warn when sending to more than:", b_many);
    QCheckBox *b_all = check(f, "Warn when I do a Reply to All", boss_reply_all_);

    f = page("Background Tasks", "The Task Status window.");
    QCheckBox *front = check(f, "Bring Task Errors to front on errors", task_front_);

    f = page("Extra Warnings", "Ask before doing these.");
    QCheckBox *w_unread = check(f, "Delete unread mail", warn_unread_);
    QCheckBox *w_queued = check(f, "Delete queued mail", warn_queued_);
    QCheckBox *w_trash = check(f, "Empty the Trash mailbox", warn_trash_);
    QCheckBox *w_subject = check(f, "Queue a message with no subject", warn_subject_);
    QCheckBox *w_quit = check(f, "Quit with messages queued to be sent", warn_quit_);

    list->setCurrentRow(0);
    auto *buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    outer->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;

    // The personality first: only if something of it changed.
    const QString mail = email->text().trimmed();
    const QString who = real_name->text().trimmed();
    a.from = who.isEmpty() ? mail : who + " <" + mail + ">";
    a.incoming = incoming->text().trimmed();
    a.user = user->text().trimmed();
    a.password = password->text();
    a.every = every->value();
    a.last = last->value();
    a.incoming_security = incomingSecurity(protocol, in_security);
    readSmtp(smtp, a);
    if (!have) a.name = "Dominant";
    bool stored = true;
    if (!sameAccount(a, before) && !(a.from == before.from && !have && mail.isEmpty()))
      stored = storeAccount(have ? 0 : -1, a);

    QSettings o("Hyades", "Hyades");
    const auto keep = [&o](const char *key, QCheckBox *box, bool &member) {
      member = box->isChecked();
      o.setValue(key, member);
    };
    keep("sendoncheck", on_check, send_on_check_);
    keep("immediate", immediate, immediate_);
    keep("toolbar", toolbar, show_toolbar_);
    keep("statusbar", status, show_status_);
    keep("largebuttons", large, large_buttons_);
    keep("autoimages", graphics, auto_images_);
    keep("notify", notify, notify_);
    keep("alert", alert, alert_);
    keep("opennew", open_box, open_new_);
    keep("filterreport", report, filter_report_);
    keep("taskfront", front, task_front_);
    keep("boss/warnoutside", b_outside, boss_warn_outside_);
    keep("boss/warninside", b_inside, boss_warn_inside_);
    keep("boss/replyall", b_all, boss_reply_all_);
    mood_warn_ = m_warn->currentIndex();
    o.setValue("mood/warn", mood_warn_);
    boss_list_ = b_list->text().trimmed();
    boss_outside_ = b_out_list->text().trimmed();
    boss_inside_ = b_in_list->text().trimmed();
    boss_many_ = b_many->value();
    o.setValue("boss/list", boss_list_);
    o.setValue("boss/outside", boss_outside_);
    o.setValue("boss/inside", boss_inside_);
    o.setValue("boss/many", boss_many_);
    keep("warn/unread", w_unread, warn_unread_);
    keep("warn/queued", w_queued, warn_queued_);
    keep("warn/trash", w_trash, warn_trash_);
    keep("warn/subject", w_subject, warn_subject_);
    keep("warn/quit", w_quit, warn_quit_);
    keep("compose/wrap", c_wrap, wrap_);
    keep("compose/keepcopies", c_keep, keep_copies_);
    keep("compose/qp", c_qp, use_qp_);
    keep("compose/tabs", c_tabs, tabs_);
    keep("compose/showsignature", c_sig, show_sig_);
    keep("styled/toolbar", st_bar, fmt_bar_);
    keep("styled/ask", st_ask, styled_ask_);
    keep("styled/signature", st_sig, sig_styles_);
    styled_send_ = st_send->currentIndex();
    o.setValue("styled/send", styled_send_);
    default_stationery_ = stationery->currentIndex() == 0 ? QString() : stationery->currentText();
    o.setValue("compose/stationery", default_stationery_);
    default_sig_ = default_sig->currentText();
    o.setValue("compose/signature", default_sig_);
    keep("reply/ctrlrall", r_ctrl, ctrl_r_all_);
    keep("reply/priority", r_prio, copy_priority_);
    keep("reply/fcc", r_fcc, fcc_);
    keep("reply/signature", r_sig, reply_sig_);
    keep("reply/selected", r_sel, quote_selected_);
    keep("reply/multiple", r_multi, multi_reply_);
    keep("reply/self", r_self, include_self_);
    keep("reply/tocc", r_cc, to_into_cc_);
    // A new size in characters wins over the place message windows had.
    if (v_width->value() != win_width_ || v_height->value() != win_height_)
      o.remove("message/window");
    win_width_ = v_width->value();
    o.setValue("view/width", win_width_);
    win_height_ = v_height->value();
    o.setValue("view/height", win_height_);
    keep("view/preview", v_preview, preview_);
    keep("view/concentrate", v_concentrate, concentrate_);
    preview_secs_ = v_read->value();
    o.setValue("view/previewread", preview_secs_);
    keep("view/opennext", v_next, open_next_);
    keep("view/trashread", v_trash_read, trash_read_);
    keep("view/zoom", v_zoom, zoom_);
    for (int column = 0; column < Columns; ++column)
      keep(qPrintable(QString("box/column%1").arg(column)), columns[column],
           column_shown_[column]);
    keep("box/lines", b_lines, grid_);
    keep("box/countselected", b_count, count_selected_);
    keep("box/closemessages", b_close, close_with_box_);
    keep("box/fumlub", b_fumlub, fumlub_);
    keep("box/dragtransfer", b_drag, drag_transfer_);
    keep("box/dragselect", b_select, drag_select_);
    keep("box/unsubscribed", b_unsub, show_unsubscribed_);
    const bool junk_was_on = junk_on_;
    keep("junk/on", j_on, junk_on_);
    junk_cutoff_ = j_cut->value();
    o.setValue("junk/threshold", junk_cutoff_);
    keep("junk/book", j_book, junk_book_);
    keep("junk/add", j_add, junk_add_);
    if (junk_on_ && !junk_was_on) relearn();  // the first lessons, from what is here
    fillTree();
    updateTrash();
    uuencode_ = a_method->currentIndex() == 1;
    o.setValue("attach/uuencode", uuencode_);
    attach_dir_ = a_dir->text();
    o.setValue("attach/dir", attach_dir_);
    keep("attach/textbody", a_body, text_in_body_);
    keep("attach/deletesaved", a_delete, delete_saved_);
    keep("complete/history", ac_history, complete_history_);
    keep("complete/book", ac_book, complete_book_);
    keep("complete/listonly", ac_list, list_only_);
    keep("complete/dropdown", ac_drop, complete_dropdown_);
    keep("complete/alpha", ac_alpha, complete_alpha_);
    keep("complete/replied", ac_replied, complete_replied_);
    complete_delay_ = ac_delay->value();
    o.setValue("complete/delay", complete_delay_);
    history_max_ = ac_max->value();
    o.setValue("complete/max", history_max_);
    o.setValue("date/local", d_local->isChecked());
    o.setValue("date/aged", d_aged->isChecked());
    o.setValue("date/fixed", d_fixed_text->text());
    o.setValue("date/recent", d_recent->text());
    o.setValue("date/old", d_old->text());
    o.setValue("date/ancient", d_ancient->text());
    o.setValue("date/hoursold", d_hours_old->value());
    o.setValue("date/hoursancient", d_hours_ancient->value());
    loadDateDisplay();
    smime_ = pg_smime->isChecked();
    o.setValue("pgp/smime", smime_);
    keep("pgp/encrypt", pg_enc, encrypt_default_);
    keep("pgp/sign", pg_sign, sign_default_);
    keep("pgp/self", pg_self, encrypt_self_);
    signer_ = pg_signer->currentData().toString();
    o.setValue("pgp/signer", signer_);
    {
      const QString server = pg_server->currentText().trimmed();
      // hkps only, and one address: a comma would add other ways to look.
      if (server.isEmpty() || (server.startsWith("hkps://") && server.size() > 7 &&
                               !server.contains(',') && !server.contains(' '))) {
        keyserver_ = server;
        o.setValue("pgp/keyserver", keyserver_);
      } else {
        say("Key server not changed: it must be one hkps:// address");
      }
    }
    o.setValue("spell/dictionary", sp_dict->currentIndex() == 0 ? QString() : sp_dict->currentText());
    o.setValue("spell/capitalized", sp_cap->isChecked());
    o.setValue("spell/allcaps", sp_caps->isChecked());
    o.setValue("spell/numbers", sp_num->isChecked());
    o.setValue("spell/mixed", sp_mixed->isChecked());
    o.setValue("spell/doubled", sp_double->isChecked());
    o.setValue("spell/suggest", sp_suggest->isChecked());
    o.setValue("spell/automatic", sp_auto->isChecked());
    o.setValue("spell/original", sp_orig->isChecked());
    o.setValue("spell/warn", sp_warn->isChecked());
    spelling.dictionary = sp_dict->currentIndex() == 0 ? QString() : sp_dict->currentText();
    spelling.capitalized = sp_cap->isChecked();
    spelling.all_caps = sp_caps->isChecked();
    spelling.numbers = sp_num->isChecked();
    spelling.mixed = sp_mixed->isChecked();
    spelling.doubled = sp_double->isChecked();
    spelling.suggest = sp_suggest->isChecked();
    spelling.automatic = sp_auto->isChecked();
    spelling.original = sp_orig->isChecked();
    spelling.warn = sp_warn->isChecked();
    speller.reopen();
    rehighlightAll();
    // Only a font the user chose: the box may not be able to show the default.
    if (family->currentFont().family() != shown_family || size->value() != shown_size) {
      QFont font = family->currentFont();
      font.setPointSize(size->value());
      message_font_ = font.toString();
      o.setValue("font", message_font_);
    }
    for (int i = 0; i < 7; ++i) {
      const QString name = names[i]->text().trimmed();
      o.setValue(QString("labels/name%1").arg(i + 1),
                 name.isEmpty() ? QString("Label %1").arg(i + 1) : name);
      o.setValue(QString("labels/color%1").arg(i + 1), colors[i].name());
    }
    if (offline->isChecked() != offline_) setOffline(offline->isChecked());
    loadLabels();
    for (int i = 0; i < label_actions_.size(); ++i)
      label_actions_[i]->setText(menuLabel(label_names[i]));
    applyDisplay();
    applySendKeys();
    applyReplyKeys();
    for (auto &entry : views_) {
      applyMailbox(entry.second);
      entry.second.model->forgetDates();
      entry.second.table->viewport()->update();
    }
    logf("options saved");
    if (!stored) {  // the personality's reason stays on the status bar
      logf("options saved, personality not: %s", qPrintable(not_stored_));
      say("Options saved; the personality not: " + not_stored_);
      return;
    }
    say("Options saved");
  }

  void serverOp(int folder, const QString &op, const QString &argument) {
    if (!online("this change on the server")) return;
    if (check_timer_ && check_timer_->isActive()) {
      say("Wait for the mail check to end");
      return;
    }
    char where[2048];
    const QString place =
        QString::fromUtf8(where, cb_.place(folder, where, sizeof where));
    unlock([this, place, op, argument](bool ok) {
      if (!ok) return;
      const QString persona = place.section('\t', 0, 0);
      int row = -1;
      for (int i = 0; i < accounts_.size(); ++i)
        if (i == 0 ? persona == "Dominant" : accounts_[i].name == persona) row = i;
      if (row < 0 || accounts_[row].incoming.isEmpty()) {
        say("No personality has this folder's server");
        return;
      }
      const Account &a = accounts_[row];
      const QByteArray config =
          "@" + op.toUtf8() + '\t' + place.section('\t', 1).toUtf8() + '\t' +
          argument.toUtf8() + '\n' +
          (row == 0 ? QByteArray("<Dominant>") : a.name.toUtf8()) + '\t' +
          a.incoming.toUtf8() + '\t' +
          QByteArray::number(a.incoming_security == 2 ? 993 : 143) + '\t' +
          QByteArray::number(a.incoming_security) + "\t0\t" + a.user.toUtf8() +
          '\t' + a.password.toUtf8() + '\n';
      if (!check_timer_) {
        check_timer_ = new QTimer(&window_);
        QObject::connect(check_timer_, &QTimer::timeout, &window_,
                         [this] { pollCheck(); });
      }
      check_new_ = 0;
      check_errors_ = 0;
      server_op_ = true;
      ++check_runs_;
      check_rows_.clear();
      logf("imap: %s on the server", qPrintable(op));
      say(op + " on the server...");
      cb_.imap_create(config.constData(), config.size());
      check_timer_->start(200);
    });
  }

  int accountRow(int folder) {
    char where[2048];
    const QString persona = QString::fromUtf8(
        where, cb_.place(folder, where, sizeof where)).section('\t', 0, 0);
    for (int i = 0; i < accounts_.size(); ++i)
      if (i == 0 ? persona == "Dominant" : accounts_[i].name == persona) return i;
    return -1;
  }

  // Mailbox > New... and Transfer > New..., as Eudora's: a new mailbox (or
  // folder) where the user says; from Transfer, the messages chosen go into
  // it, when it is made here at once (on a server it comes at the next look).
  void newFromMenu(bool transfer) {
    QStringList places;
    QList<int> numbers;
    for (int i : shown)
      if (cb_.can_hold(i)) {
        places << QString(folders[i].depth * 2, ' ') + folders[i].name;
        numbers << i;
      }
    if (numbers.isEmpty()) return;
    bool ok = false;
    const QString where = QInputDialog::getItem(&window_, transfer ? "Transfer to New" : "New",
                                                "Inside:", places, 0, false, &ok);
    if (!ok) return;
    const int parent = numbers.value(places.indexOf(where), numbers.first());
    if (!transfer) {
      const auto kind = QMessageBox::question(&window_, "New", "A mailbox? (No: a folder)",
                                              QMessageBox::Yes | QMessageBox::No |
                                                  QMessageBox::Cancel);
      if (kind == QMessageBox::Cancel) return;
      newFolder(parent, kind == QMessageBox::Yes);
      return;
    }
    if (cb_.can_hold(parent) == 2) {
      say("On a server: make the mailbox first, then transfer to it");
      newFolder(parent, true);
      return;
    }
    const QSet<int> before(shown.cbegin(), shown.cend());
    newFolder(parent, true);
    for (int i : shown)
      if (!before.contains(i) && cb_.has_box(i)) {
        moveSelected(i);
        return;
      }
  }

  void newFolder(int parent, bool mailbox) {
    bool ok = false;
    const QString title = mailbox ? "New Mailbox" : "New Subfolder";
    const QString name = QInputDialog::getText(
        &window_, title, "Name:", QLineEdit::Normal, "", &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    if (cb_.can_hold(parent) == 2) {
      serverOp(parent, "CREATE", name);
      return;
    }
    const QByteArray bytes = name.toUtf8();
    const int made =
        cb_.make_folder(parent, bytes.constData(), bytes.size(), mailbox ? 1 : 0);
    if (made > 0) {
      logf("made a %s in %s", mailbox ? "mailbox" : "folder",
           qPrintable(folders[parent].name));
      rereadFolders();
      say(title + ": " + name);
    } else {
      say(made == 0 ? "There is already a mailbox or folder called " + name
                    : "That name cannot be used for a mailbox: " + name);
    }
  }

  // A folder and all it holds: their windows close and what is held of them
  // goes, since the names on the disk are about to change.
  void releaseFolder(int folder) {
    QList<int> group{folder};
    int at = shown.indexOf(folder);
    while (++at < shown.size() && folders[shown[at]].depth > folders[folder].depth)
      group << shown[at];
    for (int f : group) {
      const auto view = views_.find(f);
      if (view != views_.end()) {
        if (view_ == &view->second) view_ = nullptr;
        view->second.sub->close();
      }
      for (QMdiSubWindow *sub : messages_.keys())
        if (messages_.value(sub).folder == f) sub->close();
      cb_.forget(f);
    }
  }

  void folderChanged(int result, const QString &done, const QString &name) {
    rereadFolders(true);
    say(result > 0 ? done
        : result == 0 ? "There is already a mailbox or folder called " + name
                      : "That cannot be done to " + name);
  }

  void renameFolder(int folder) {
    bool ok = false;
    const QString old = folders[folder].name;
    const QString name = QInputDialog::getText(
        &window_, "Rename", "New name:", QLineEdit::Normal, old, &ok).trimmed();
    if (!ok || name.isEmpty() || name == old) return;
    releaseFolder(folder);
    if (cb_.can_change(folder) == 2) {
      serverOp(folder, "RENAME", name);
      return;
    }
    const QByteArray bytes = name.toUtf8();
    folderChanged(cb_.change_folder(folder, bytes.constData(), bytes.size(), -1),
                  "Renamed to " + name, name);
  }

  void deleteFolder(int folder) {
    if (!cb_.can_change(folder)) return;
    const QString name = folders[folder].name;
    if (QMessageBox::warning(&window_, "Delete",
                             (cb_.can_change(folder) == 2
                                  ? "Remove " + name + " from the SERVER and "
                                    "everything in it? This cannot be undone."
                                  : "Remove " + name + " and everything in it? "
                                    "This cannot be undone."),
                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
        QMessageBox::Yes)
      return;
    releaseFolder(folder);
    if (cb_.can_change(folder) == 2) {
      serverOp(folder, "DELETE", "");
      return;
    }
    folderChanged(cb_.change_folder(folder, "", 0, -1), "Removed " + name, name);
  }

  void moveFolder(int folder, int target) {
    if (!cb_.can_change(folder)) return;
    if (cb_.can_change(folder) == 2) {
      char from[2048], to[2048];
      const int a = cb_.place(folder, from, sizeof from);
      const int b = cb_.can_hold(target) == 2 ? cb_.place(target, to, sizeof to) : 0;
      const QString mine = QString::fromUtf8(from, a), goal = QString::fromUtf8(to, b);
      if (b == 0 || mine.section('\t', 0, 0) != goal.section('\t', 0, 0)) {
        say("A server's mailbox can move only within its account");
        return;
      }
      releaseFolder(folder);
      serverOp(folder, "MOVE", goal.section('\t', 1));
      return;
    }
    if (cb_.can_hold(target) != 1) {
      say("A local mailbox can be moved only within Local");
      return;
    }
    releaseFolder(folder);
    const QString name = folders[folder].name;
    folderChanged(cb_.change_folder(folder, "", 0, target),
                  "Moved " + name + " to " + folders[target].name, name);
  }

  // The mailbox itself, if it is one, and every mailbox the folder holds.
  QList<int> boxesUnder(int folder) const {
    QList<int> boxes;
    const int at = shown.indexOf(folder);
    if (at < 0) return boxes;
    if (cb_.has_box(folder)) boxes << folder;
    for (int k = at + 1; k < shown.size() && folders[shown[k]].depth > folders[folder].depth; ++k)
      if (cb_.has_box(shown[k])) boxes << shown[k];
    return boxes;
  }

  // Mailboxes' context menu: every unread message under the folder is read;
  // for a server's mailbox the change reaches it at the next check.
  void markAllRead(int folder) {
    const QString bullet = QString::fromUtf8("•");
    int marked = 0;
    for (int box : boxesUnder(folder)) {
      if (cb_.unread(box) == 0) continue;
      long total = 0;
      const int rows = cb_.open(box, &total);
      int here = 0;
      for (int row = 0; row < rows; ++row) {
        char buf[64];
        const int n = cb_.cell(box, row, Status, buf, sizeof buf);
        if (QString::fromUtf8(buf, qMax(0, n)) != bullet) continue;
        cb_.mark_read(box, row, 1);
        ++here;
      }
      if (here > 0) refresh(box);
      marked += here;
    }
    logf("mark all as read: %d messages under %s", marked,
         qPrintable(folders[folder].name));
    say(QString("Marked %1 messages as read").arg(marked));
  }

  // Mailboxes' context menu: every message under the folder goes to Trash,
  // as Delete sends the chosen ones, so Undelete can bring them back.
  void deleteAllMessages(int folder) {
    const int trash = folderNamed("Trash");
    if (trash < 0) {
      logf("ERR delete all: there is no Trash mailbox");
      notBuilt("Delete without a Trash mailbox");
      return;
    }
    struct BoxWork {
      int box;
      QVector<int> ids;
    };
    QVector<BoxWork> work;
    int total = 0, unread = 0, queued = 0;
    for (int box : boxesUnder(folder)) {
      if (box == trash) continue;  // Empty Trash is its own command
      long total_k = 0;
      const int rows = cb_.open(box, &total_k);
      if (rows <= 0) continue;
      BoxWork here{box, {}};
      for (int row = 0; row < rows; ++row) {
        here.ids << cb_.id_of(box, row);
        char buf[64];
        const int n = cb_.cell(box, row, Status, buf, sizeof buf);
        const QString status = QString::fromUtf8(buf, qMax(0, n));
        if (status == QString::fromUtf8("\u2022")) ++unread;
        if (status == "Q") ++queued;
      }
      total += here.ids.size();
      if (!here.ids.isEmpty()) work << here;
    }
    if (total == 0) {
      say(folders[folder].name + " has no messages");
      return;
    }
    const QString what =
        work.size() == 1 ? folders[work.first().box].name : folders[folder].name;
    QString text = QString("Delete all %1 messages in %2?").arg(total).arg(what);
    text += "\n\nThey go to Trash, where Undelete can bring them back.";
    if (warn_unread_ && unread > 0)
      text += QString("\n%1 of them are unread.").arg(unread);
    if (warn_queued_ && queued > 0)
      text += QString("\n%1 of them are queued to be sent.").arg(queued);
    QMessageBox ask(QMessageBox::Question, "Delete All Messages", text,
                    QMessageBox::Yes | QMessageBox::No, &window_);
    ask.setDefaultButton(QMessageBox::No);
    if (ask.exec() != QMessageBox::Yes) return;
    for (const BoxWork &each : work) noteOriginsFor(each.box, each.ids);
    int moved = 0;
    for (const BoxWork &each : work)
      for (int id : each.ids) moved += cb_.move(each.box, id, trash);
    for (const BoxWork &each : work) refresh(each.box);
    refresh(trash);
    countStat("deleted", moved);
    say(QString("Moved %1 messages to Trash").arg(moved));
    logf("delete all: %d of %d from %s to Trash", moved, total,
         qPrintable(folders[folder].name));
  }

  void mailboxMenu(const QPoint &at) {
    QTreeWidgetItem *item = mail_tree_->itemAt(at);
    const int folder = item ? item->data(0, Qt::UserRole).toInt() : 0;  // Local
    QMenu menu;
    QAction *open = nullptr, *filter = nullptr, *empty = nullptr;
    QAction *new_box = nullptr, *new_folder = nullptr;
    if (cb_.can_hold(folder)) {
      new_box = menu.addAction("New Mailbox...");
      new_folder = menu.addAction("New Subfolder...");
    }
    if (item && cb_.has_box(folder)) {
      if (!menu.isEmpty()) menu.addSeparator();
      open = menu.addAction("Open");
      filter = menu.addAction("Filter Messages");
    }
    QAction *rename = nullptr, *remove = nullptr, *sub = nullptr, *resync = nullptr,
            *refresh_list = nullptr, *show_off = nullptr;
    if (item && cb_.can_change(folder)) {
      if (!menu.isEmpty()) menu.addSeparator();
      rename = menu.addAction("Rename...");
      remove = menu.addAction("Delete");
    }
    const bool off = folders[folder].name.endsWith(" (unsubscribed)");
    if (item && cb_.can_hold(folder) == 2) {
      if (!menu.isEmpty()) menu.addSeparator();
      if (cb_.can_change(folder) == 2)
        sub = menu.addAction(off ? "Subscribe" : "Unsubscribe");
      resync = menu.addAction("Resynchronize Mailbox");
      refresh_list = menu.addAction("Refresh Mailbox List");
      if (folders[folder].depth == 0) {
        show_off = menu.addAction("Show Unsubscribed");
        show_off->setCheckable(true);
        show_off->setChecked(show_unsubscribed_);
      }
    }
    QAction *all_read = nullptr, *delete_all = nullptr;
    if (item) {
      int unread = 0;
      bool has_mail = false;
      for (int box : boxesUnder(folder)) {
        unread += cb_.unread(box);
        if (box != folderNamed("Trash")) has_mail = true;
      }
      if (!menu.isEmpty()) menu.addSeparator();
      all_read = menu.addAction("Mark All as Read");
      all_read->setEnabled(unread > 0);
      delete_all = menu.addAction("Delete All Messages");
      delete_all->setEnabled(has_mail);
    }
    if (menu.isEmpty()) return;
    if (folder == folderNamed("Trash")) {
      menu.addSeparator();
      empty = menu.addAction("Empty Trash");
    }
    QAction *chosen = menu.exec(mail_tree_->viewport()->mapToGlobal(at));
    if (!chosen) return;
    if (chosen == all_read) {
      markAllRead(folder);
    } else if (chosen == delete_all) {
      deleteAllMessages(folder);
    } else if (chosen == show_off) {
      show_unsubscribed_ = !show_unsubscribed_;
      QSettings("Hyades", "Hyades").setValue("box/unsubscribed", show_unsubscribed_);
      fillTree();
    } else if (chosen == sub) {
      serverOp(folder, off ? "SUBSCRIBE" : "UNSUBSCRIBE", "");
    } else if (chosen == resync || chosen == refresh_list) {
      unlock([this, folder](bool ok) {
        if (ok) checkMail({accountRow(folder)});
      });
    } else if (chosen == rename) {
      renameFolder(folder);
    } else if (chosen == remove) {
      deleteFolder(folder);
    } else if (chosen == new_box) {
      newFolder(folder, true);
    } else if (chosen == new_folder) {
      newFolder(folder, false);
    } else if (chosen == open) {
      openMailbox(folder);
    } else if (chosen == filter) {
      filterFolder(folder);
    } else if (chosen == empty) {
      emptyTrash();
    }
  }

  void buildMailboxes() {
    auto *tree = new MailboxTree(nullptr);
    tree->dropped = [this](int target) {
      // Not inside the drag, whose own loop still refers to the table's rows.
      QTimer::singleShot(0, &window_, [this, target] { moveSelected(target); });
    };
    tree->setHeaderHidden(true);
    tree->setIndentation(14);
    tree->setUniformRowHeights(true);
    tree->movable = [this](int folder) { return cb_.can_change(folder) != 0; };
    tree->moved = [this](int folder, int target) {
      QTimer::singleShot(0, &window_,
                         [this, folder, target] { moveFolder(folder, target); });
    };
    tree->setDragEnabled(true);
    auto *del = new QShortcut(Qt::Key_Delete, tree);
    del->setContext(Qt::WidgetShortcut);
    QObject::connect(del, &QShortcut::activated, &window_, [this] {
      QTreeWidgetItem *item = mail_tree_->currentItem();
      if (item) deleteFolder(item->data(0, Qt::UserRole).toInt());
    });
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(tree, &QTreeWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &at) { mailboxMenu(at); });
    tree->setAcceptDrops(true);
    tree->viewport()->setAcceptDrops(true);
    mail_tree_ = tree;
    fillTree();
    QObject::connect(tree, &QTreeWidget::itemActivated, &window_,
                     [this](QTreeWidgetItem *item, int) {
                       openMailbox(item->data(0, Qt::UserRole).toInt());
                     });
    tree->setMinimumWidth(170);
    // As Eudora 7 starts, three groups: Mailboxes and Personalities docked
    // on the left, 180 wide, Mailboxes in front; Task Status docked at the
    // bottom, 80 high, its tabs on the left, hidden; Address Book and Filter
    // Report one MDI window the size of the area, hidden.
    left_group_ = wazoo_.addGroup(wazoo::Mode::Docked);
    wazoo_.add("mailboxes", "Mailboxes", tree, left_group_, tabIcon("mailboxes"));
    buildFileBrowser();
    buildStationery();  // as Eudora's left bar: Mailboxes, Stationery, Signatures, Personalities
    buildSignatures();
    buildPersonalities();
    wazoo_.show("personalities");
    wazoo_.show("mailboxes");  // last, so it is the tab in front
    // Hyades's mark at the foot of the left column, as Eudora's was.
    auto *brand = new QDockWidget(&window_);
    brand->setObjectName("hyades-brand");
    brand->setFeatures(QDockWidget::NoDockWidgetFeatures);
    brand->setTitleBarWidget(new QWidget(brand));
    brand->toggleViewAction()->setVisible(false);
    auto *mark = new QLabel(brand);
    mark->setAlignment(Qt::AlignCenter);
    mark->setFixedHeight(132);
    mark->setStyleSheet("background-color: #10192a;");
    const QPixmap art(iconPath("hyades.png"));
    if (!art.isNull())
      mark->setPixmap(art.scaled(132, 132, Qt::KeepAspectRatio,
                                 Qt::SmoothTransformation));
    brand->setWidget(mark);
    if (QDockWidget *mailboxes = wazoo_.dock("mailboxes")) {
      window_.splitDockWidget(mailboxes, brand, Qt::Vertical);
      window_.resizeDocks({mailboxes, brand}, {180, 180}, Qt::Horizontal);
    } else {
      window_.addDockWidget(Qt::LeftDockWidgetArea, brand);
    }
    // On Wayland a floating dock cannot be dragged back: the Tools menu docks it.
    wazoo_.dock_floating_on_show = QGuiApplication::platformName().startsWith("wayland");
    buildTools();
  }

  // Eudora's Signatures window: every signature; double-click to edit, and
  // New, Rename, Delete from its menu (Standard and Alternate stay).
  void buildSignatures() {
    sig_list_ = new QListWidget;
    sig_list_->setContextMenuPolicy(Qt::CustomContextMenu);
    refreshSignatures();
    QObject::connect(sig_list_, &QListWidget::itemActivated, &window_,
                     [this](QListWidgetItem *item) { editSignature(item->text()); });
    QObject::connect(sig_list_, &QWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &at) {
      QListWidgetItem *item = sig_list_->itemAt(at);
      const QString name = item ? item->text() : QString();
      const bool own = item && name != "Standard" && name != "Alternate";
      QMenu menu;
      QAction *fresh = menu.addAction("New...");
      QAction *edit = menu.addAction("Edit");
      edit->setEnabled(item != nullptr);
      QAction *rename = menu.addAction("Rename...");
      rename->setEnabled(own);
      QAction *remove = menu.addAction("Delete");
      remove->setEnabled(own);
      QAction *chosen = menu.exec(sig_list_->viewport()->mapToGlobal(at));
      if (chosen == fresh) newSignature();
      else if (chosen == edit) editSignature(name);
      else if (chosen == rename) renameSignature(name);
      else if (chosen == remove) deleteSignature(name);
    });
    auto *del = new QShortcut(Qt::Key_Delete, sig_list_);
    del->setContext(Qt::WidgetShortcut);
    QObject::connect(del, &QShortcut::activated, &window_, [this] {
      if (QListWidgetItem *item = sig_list_->currentItem()) deleteSignature(item->text());
    });
    wazoo_.add("signatures", "Signatures", sig_list_, left_group_, tabIcon("signatures"));
  }

  // The list, and the choice of signature in the messages being written.
  void refreshSignatures() {
    const QStringList names = signatureNames();
    if (sig_list_) {
      const QString current = sig_list_->currentItem() ? sig_list_->currentItem()->text() : QString();
      sig_list_->clear();
      sig_list_->addItems(names);
      const auto found = sig_list_->findItems(current, Qt::MatchExactly);
      if (!found.isEmpty()) sig_list_->setCurrentItem(found.first());
    }
    QStringList items = names;
    items.insert(1, "None");
    for (Composer &c : composers_) {
      const QString chosen = c.signature->currentText();
      c.signature->clear();
      c.signature->addItems(items);
      c.signature->setCurrentText(items.contains(chosen) ? chosen : QString("None"));
    }
  }

  void newSignature() {
    bool ok = false;
    const QString name =
        QInputDialog::getText(&window_, "New Signature", "Name:", QLineEdit::Normal, {}, &ok)
            .trimmed();
    if (!ok) return;
    if (const QString why = badSignatureName(name); !why.isEmpty()) {
      say(why);
      return;
    }
    QDir().mkpath(dataPath("signatures"));
    writeFile(signaturePath(name), QString());
    refreshSignatures();
    editSignature(name);
  }

  void renameSignature(const QString &name) {
    bool ok = false;
    const QString to = QInputDialog::getText(&window_, "Rename Signature", "New name:",
                                             QLineEdit::Normal, name, &ok)
                           .trimmed();
    if (!ok || to == name) return;
    if (const QString why = badSignatureName(to); !why.isEmpty()) {
      say(why);
      return;
    }
    const QString from = signaturePath(name);
    if (!QFile::rename(from, signaturePath(to))) {
      say("Cannot rename " + name);
      return;
    }
    if (QFile::exists(from + ".html")) QFile::rename(from + ".html", signaturePath(to) + ".html");
    if (default_sig_ == name) {
      default_sig_ = to;
      QSettings("Hyades", "Hyades").setValue("compose/signature", to);
    }
    for (Composer &c : composers_)
      if (c.signature->currentText() == name) {
        refreshSignatures();
        c.signature->setCurrentText(to);
      }
    refreshSignatures();
  }

  void deleteSignature(const QString &name) {
    if (name == "Standard" || name == "Alternate") return;
    if (QMessageBox::question(&window_, "Delete Signature",
                              "Delete the signature " + name + "?") != QMessageBox::Yes)
      return;
    QFile::remove(signaturePath(name));
    QFile::remove(signaturePath(name) + ".html");
    if (default_sig_ == name) {
      default_sig_ = "Standard";
      QSettings("Hyades", "Hyades").setValue("compose/signature", default_sig_);
    }
    refreshSignatures();
  }

  // Task Status, Filter Report and Address Book: their pages are made once,
  // empty, and live as long as the program; Tools shows them.
  void buildTools() {
    wazoo_.sub_created = [this](const QString &name, QMdiSubWindow *sub) {
      const QString memory = "wazoo/" + name;
      const QSettings o("Hyades", "Hyades");
      const QRect area = mdi_.viewport()->rect();
      if (o.value(memory + "/geometry").toRect().isValid()) {
        placeSub(sub, memory);
      } else if (name == QString("window-%1").arg(mdi_group_) && !area.isEmpty()) {
        // Eudora's first MDI group, Address Book and Filter Report, fills the area.
        sub->setGeometry(0, 0, area.width(), std::max(area.height(), 355));
      }
      if (o.value(memory + "/maximized").toBool()) sub->setWindowState(Qt::WindowMaximized);
      new PlaceMemory(sub, memory, true);
    };
    // A tool coming in front reads its rows; the Address Book reads its
    // files again each time its window opens: the server's book may have
    // changed meanwhile.
    wazoo_.showing = [this](const QString &key, bool opened) {
      if (key == "book") {
        if (opened || !book_loaded_) {
          loadBook();
          loadRemote();
          book_loaded_ = true;
        }
        refreshBook();
      } else if (key == "report") {
        refreshReport();
      } else if (key == "tasks") {
        refreshTasks();
      } else if (key == "personalities") {
        refreshPersonalities();
      }
    };
    mdi_group_ = wazoo_.addGroup(wazoo::Mode::Mdi, Qt::LeftDockWidgetArea, QSize(900, 360));
    bottom_group_ = wazoo_.addGroup(wazoo::Mode::Docked, Qt::BottomDockWidgetArea,
                                    QSize(640, 420), QTabWidget::West);
    buildTasks();
    buildBook();  // before Filter Report: the order of their tabs, as Eudora's
    buildReport();
    buildLinkHistory();
  }

  // Where the MDI window kept under memory was, inside the area as it is now.
  void placeSub(QMdiSubWindow *sub, const QString &memory) {
    const QSettings o("Hyades", "Hyades");
    QRect place = o.value(memory + "/geometry").toRect();
    // Inside the area as it is now: the main window may have shrunk.
    const QRect area = mdi_.viewport()->rect();
    if (place.isValid() && window_.isVisible() && !area.isEmpty()) {
      place.setSize(place.size().boundedTo(area.size()));
      place.moveTo(qBound(area.left(), place.left(), area.right() - place.width() + 1),
                   qBound(area.top(), place.top(), area.bottom() - place.height() + 1));
    }
    if (place.isValid()) sub->setGeometry(place);
  }

  // The arrangement of the tool windows, for the next start.
  void keepTools() {
    QSettings settings("Hyades", "Hyades");
    wazoo_.save(settings);
    settings.sync();
    if (settings.status() != QSettings::NoError)
      logf("ERR wazoo: cannot write %s\n", qPrintable(settings.fileName()));
  }

  void addKeyButton(QHBoxLayout *bar, int folder, int id) {
    QObject::connect(barButton(bar, "Add Key"), &QToolButton::clicked, &window_,
                     [this, folder, id] { addKeyFrom(folder, id, false); });
  }

  // A signature not checked yet is checked in a thread of its own: GPGME may
  // ask the network, and the window does not wait. The outcome then takes
  // the place of the "checking" line wherever the message is shown.
  void watchSignature(int folder, int id, const QString &body) {
    if (!body.startsWith(QStringLiteral("PGP: Signed: checking"))) return;
    char where[4096];
    const int n = cb_.path(folder, id, where, sizeof where);
    if (n <= 0) return;
    const QByteArray path(where, n);
    if (checking_.contains(path)) return;
    checking_ << path;
    auto guard = alive_;
    std::thread([this, guard, path, folder, id] {
      gd_pgp_check(path.constData(), path.size());
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (!guard->open) return;
      QMetaObject::invokeMethod(&window_, [this, path, folder, id] {
        checking_.remove(path);
        signatureChecked(folder, id);
      }, Qt::QueuedConnection);
    }).detach();
  }

  void signatureChecked(int folder, int id) {
    const auto found = views_.find(folder);
    if (found == views_.end()) return;
    View &v = found->second;
    const int row = v.model->rowOf(id);
    if (row < 0) return;
    const QString body = v.model->body(row);
    const QString line = body.section('\n', 0, 0);
    if (!line.startsWith("PGP: ") || line.startsWith("PGP: Signed: checking")) return;
    logf("signature: %s", qPrintable(line.mid(5)));
    const auto put = [&line](QPlainTextEdit *text) {
      QTextCursor first(text->document()->firstBlock());
      if (!first.block().text().startsWith("PGP: Signed: checking")) return;
      first.select(QTextCursor::BlockUnderCursor);
      first.insertText(line);
    };
    if (v.preview) {
      const QModelIndexList picked = v.table->selectionModel()->selectedRows();
      if (picked.size() == 1 && v.model->id(picked.first().row()) == id) put(v.preview);
    }
    for (const OpenMessage &m : messages_)
      if (m.folder == folder && m.id == id) {
        put(m.text);
        if (line.startsWith("PGP: Unknown key")) addKeyButton(m.bar, folder, id);
      }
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
    for (int i : shown)
      if (folders[i].name == name) return i;
    return -1;
  }

  // Tells Ada which mailbox is Trash and whether moves into it mark read.
  void updateTrash() {
    cb_.set_trash(folderNamed("Trash"), trash_read_ ? 1 : 0);
  }

  // The folder of the mailbox window that a pointer in views_ belongs to.
  int folderOf(const View *view) const {
    for (const auto &entry : views_)
      if (&entry.second == view) return entry.first;
    return -1;
  }

  void refresh(int folder) {
    cb_.commit(folder);
    markLater(folder);
    const auto found = views_.find(folder);
    if (found == views_.end()) return;
    View &view = found->second;
    view.model->reload();
    QHeaderView *header = view.table->horizontalHeader();
    view.table->sortByColumn(header->sortIndicatorSection(),
                             header->sortIndicatorOrder());
    view.counter->setText(counterText(view));
  }

  // The size box: messages/K/0K, with the selected ones first if asked.
  QString counterText(const View &view) const {
    const QString base = QString("%1/%2K/0K")
                             .arg(view.model->rowCount({}))
                             .arg(view.model->totalK());
    if (!count_selected_) return base;
    return QString("%1/").arg(view.table->selectionModel()
                                  ? view.table->selectionModel()->selectedRows().size()
                                  : 0) +
           base;
  }

  bool unreadAt(const View &view, int row) const {
    return view.model->text(row, Status) == QString::fromUtf8("\u2022");
  }

  // The First Unread Message of the Last Unread Block (FUMLUB).
  void selectFumlub(View &view) {
    int row = view.model->rowCount({}) - 1;
    while (row >= 0 && !unreadAt(view, row)) --row;
    if (row < 0) return;
    while (row > 0 && unreadAt(view, row - 1)) --row;
    view.table->selectRow(row);
    view.table->scrollTo(view.model->index(row, Status));
  }

  void applyMailbox(View &view) {
    QHeaderView *header = view.table->horizontalHeader();
    for (int column = 0; column < Columns; ++column)
      header->setSectionHidden(column, !column_shown_[column]);
    view.table->setShowGrid(grid_);
    view.table->setDragEnabled(drag_transfer_);
    view.counter->setText(counterText(view));
    if (view.preview) view.preview->setVisible(preview_);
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
    QMdiSubWindow *reading =
        messages_.contains(mdi_.activeSubWindow()) ? mdi_.activeSubWindow() : nullptr;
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
    if (moved > 0) relearn();  // a move by hand is a lesson, a correction maybe
    // Options > Viewing Mail: the next message opens, if it is unread.
    if (open_next_ && reading && moved > 0) {
      reading->close();
      const int row = currentRow();
      if (row >= 0 && unreadAt(*view_, row)) openMessage(view_->model, row);
    }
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
    if (view_) {
      int unread = 0, queued = 0;
      for (int row : selectedRows()) {
        const QString status = view_->model->text(row, Status);
        if (status == QString::fromUtf8("\u2022")) ++unread;
        if (status == "Q") ++queued;
      }
      if (warn_unread_ && unread > 0 &&
          QMessageBox::question(&window_, "Delete",
                                QString("Delete %1 unread messages?").arg(unread)) !=
              QMessageBox::Yes)
        return;
      if (warn_queued_ && queued > 0 &&
          QMessageBox::question(&window_, "Delete",
                                QString("Delete %1 messages queued to be sent?")
                                    .arg(queued)) != QMessageBox::Yes)
        return;
    }
    noteOrigins(folderOf(view_));
    countStat("deleted", int(selectedRows().size()));
    moveSelected(trash);
  }

  // ------- Junk mail -------

  bool junkActive() const { return junk_on_; }

  // The account line above a folder in the tree: Local, or a personality's.
  int accountOf(int folder) const {
    int account = -1;
    for (int i : shown) {
      if (folders[i].depth == 0) account = i;
      if (i == folder) return account;
    }
    return -1;
  }

  // The account's junk mailbox on the server: the one the last check found it
  // to be or, before a check has, by the names Check_Account in mail_imap.adb
  // knows it by; -1 for Local or an account without one.
  int junkFolder(int folder) {
    static const QStringList names{"junk", "spam", "spamverdacht", "junk email",
                                   "junk e-mail", "junk mail"};
    const int account = accountOf(folder);
    if (account < 0 || folders[account].name == "Local") return -1;
    bool inside = false;
    int named = -1;
    for (int i : shown) {
      if (i == account) {
        inside = true;
        continue;
      }
      if (!inside) continue;
      if (folders[i].depth == 0) break;
      if (!cb_.has_box(i)) continue;
      if (cb_.role_of(i) == RoleJunk) return i;
      if (named >= 0) continue;
      char buf[1024];
      const int n = cb_.place(i, buf, sizeof buf);
      QString leaf = QString::fromUtf8(buf, qMax(0, n)).section('\t', 1).section('/', -1);
      if (leaf.endsWith(".sbd")) leaf.chop(4);
      if (names.contains(leaf.toLower())) named = i;
    }
    return named;
  }

  // From the X-GrumpyDove-Junk header Mail_Junk wrote on arrival, 0 .. 1;
  // -1 if none. Mail from before the map has bogofilter's X-Bogosity.
  double spamicity(int folder, int id) {
    const QString score = header(folder, id, "x-grumpydove-junk").trimmed();
    if (!score.isEmpty()) {
      bool ok = false;
      const int value = score.toInt(&ok);
      return ok ? qBound(0, value, 100) / 100.0 : -1;
    }
    const QString bogosity = header(folder, id, "x-bogosity");
    const int at = bogosity.indexOf("spamicity=");
    if (at < 0) return -1;
    bool ok = false;
    const double value = bogosity.mid(at + 10).section(',', 0, 0).trimmed().toDouble(&ok);
    return ok ? value : -1;
  }

  QString senderAddress(int folder, int id) {
    char sender[2048];
    const int n = cb_.sender(folder, id, sender, sizeof sender);
    return QString::fromUtf8(sender, qMax(0, n)).section('\t', 1).trimmed().toLower();
  }

  QSet<QString> knownAddresses() {
    loadBook();
    loadRemote();
    QSet<QString> known;
    for (const Contact &c : contacts_)
      for (const QString &a : listItems(c.address)) known << a.toLower();
    for (const RemoteContact &c : remote_) known << c.address.trimmed().toLower();
    return known;
  }

  // Message > Junk and Not Junk. In an account, to and from its junk mailbox
  // on the server, and the account's map learns, as after any move; under
  // Local, between Junk and In.
  void junkSelected(bool junk) {
    const int folder = folderOf(view_);
    const QList<int> rows = selectedRows();
    if (folder < 0 || rows.isEmpty()) {
      say("Select the messages in a mailbox first");
      return;
    }
    const int account = accountOf(folder);
    const bool local = account < 0 || folders[account].name == "Local";
    const int junk_box = local ? folderNamed("Junk") : junkFolder(folder);
    if (junk_box < 0) {
      say("This account has no junk mailbox on the server");
      return;
    }
    if (junk && folder == junk_box) {
      say("Already in the junk mailbox");
      return;
    }
    if (!junk && folder != junk_box) {
      say("Not Junk takes messages out of the junk mailbox");
      return;
    }
    if (!junk && junk_add_) {
      const QSet<QString> known = knownAddresses();
      int added = 0;
      for (int row : rows) {
        const int id = view_->model->id(row);
        char sender[2048];
        const int n = cb_.sender(folder, id, sender, sizeof sender);
        const QStringList who = QString::fromUtf8(sender, qMax(0, n)).split('\t');
        if (who.size() != 2 || who[1].trimmed().isEmpty() ||
            known.contains(who[1].trimmed().toLower()))
          continue;
        contacts_ << Contact{who[0].trimmed(), who[1].trimmed(), "", false};
        ++added;
      }
      if (added > 0) {
        saveBook();
        refreshBook();
        logf("not junk: %d senders added to the address book", added);
      }
    }
    moveSelected(junk ? junk_box : local ? folderNamed("In") : account);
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

  void toggleStar() {
    for (int row : selectedRows())
      view_->model->setStarred(row, view_->model->starredOf(row) ? 0 : 1);
  }

  // Message > Change > Queueing, as Eudora's: the queued messages chosen in
  // Out go with the next Send Queued, or on or after a time.
  void changeQueueing() {
    const int out = folderNamed("Out");
    if (!view_ || view_->model->folder() != out) {
      say("Queueing is for queued messages in Out");
      return;
    }
    const QList<int> rows = selectedRows();
    if (rows.isEmpty()) return;
    QDialog dialog(&window_);
    dialog.setWindowTitle("Change Queueing");
    auto *layout = new QVBoxLayout(&dialog);
    auto *now = new QRadioButton("With the next Send Queued");
    auto *later = new QRadioButton("On or after:");
    auto *when = new QDateTimeEdit(QDateTime::currentDateTime().addSecs(3600));
    when->setCalendarPopup(true);
    when->setDisplayFormat(QLocale().dateTimeFormat(QLocale::ShortFormat));
    const QString was = header(out, view_->model->id(rows.first()), "x-grumpydove-send-at");
    bool timed = false;
    const qint64 minutes = was.trimmed().toLongLong(&timed);
    if (timed && minutes > 0) when->setDateTime(QDateTime::fromSecsSinceEpoch(minutes * 60));
    (timed && minutes > 0 ? later : now)->setChecked(true);
    when->setEnabled(later->isChecked());
    QObject::connect(later, &QRadioButton::toggled, when, &QWidget::setEnabled);
    layout->addWidget(now);
    auto *row = new QHBoxLayout;
    row->addWidget(later);
    row->addWidget(when);
    layout->addLayout(row);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    const int value = later->isChecked() ? int(when->dateTime().toSecsSinceEpoch() / 60) : 0;
    int changed = 0;
    for (int r : rows) {
      const int id = view_->model->id(r);
      if (header(out, id, "x-grumpydove-send-at").isEmpty() && value == 0) continue;
      cb_.send_at(out, r, value);
      ++changed;
    }
    refresh(out);
    say(value == 0 ? QString("%1 messages go with the next Send Queued").arg(changed)
                   : QString("%1 messages go on or after %2")
                         .arg(changed)
                         .arg(QLocale().toString(when->dateTime(), QLocale::ShortFormat)));
  }

  // Each minute: the queued messages whose time has come go, those alone.
  void sendDue() {
    if (send_timer_ && send_timer_->isActive()) return;
    const int out = folderNamed("Out");
    if (out < 0 || !online("sending the messages queued for now", false)) return;
    QByteArray buf(64 * 1024, 0);
    const int got = cb_.due(out, buf.data(), buf.size());
    QSet<int> ids;
    for (const QByteArray &line : buf.left(qMax(0, got)).split('\n'))
      if (!line.isEmpty()) ids.insert(line.toInt());
    if (ids.isEmpty()) return;
    logf("send: %d queued for now", int(ids.size()));
    sendQueued({}, ids);
  }

  void setStatus(int value) {
    if (!view_) return;
    const bool out = view_->model->folder() == folderNamed("Out");
    if ((value >= 4) != out) {
      say(value >= 4 ? "Queued, Unsendable and Sent are for messages in Out"
                     : "Unread, Read, Replied and Forwarded are for messages received");
      return;
    }
    for (int row : selectedRows()) view_->model->setStatus(row, value);
  }

  void markSelected(bool read) {
    for (int row : selectedRows()) view_->model->setRead(row, read);
  }

  // Where each message sent to Trash came from, by the name of its file,
  // for Undelete; forgotten when Trash is emptied.
  QString originsPath() const { return dataPath("trash-origins.ini"); }

  QString baseName(int folder, int id) {
    char where[4096];
    const int n = cb_.path(folder, id, where, sizeof where);
    if (n <= 0) return {};
    return QFileInfo(QString::fromUtf8(where, n)).fileName().section(":2,", 0, 0);
  }

  void noteOriginsFor(int folder, const QVector<int> &ids) {
    if (folder < 0 || ids.isEmpty()) return;
    QSettings origins(originsPath(), QSettings::IniFormat);
    const QString from = folderPath(folder);
    for (int id : ids) {
      const QString base = baseName(folder, id);
      if (!base.isEmpty())
        origins.setValue("from/" + QString::fromLatin1(QUrl::toPercentEncoding(base)), from);
    }
  }

  void noteOrigins(int folder) {
    if (!view_ || folder < 0) return;
    QVector<int> ids;
    for (int row : selectedRows()) ids << view_->model->id(row);
    noteOriginsFor(folder, ids);
  }

  // Message > Undelete: the messages chosen in Trash go back where they were
  // deleted from; those whose mailbox is unknown, or gone, stay.
  void undeleteSelected() {
    const int trash = folderNamed("Trash");
    if (!view_ || folderOf(view_) != trash) {
      say("Undelete works on messages in Trash");
      return;
    }
    QSettings origins(originsPath(), QSettings::IniFormat);
    QMap<int, QList<int>> back;  // mailbox -> ids
    int unknown = 0;
    for (int row : selectedRows()) {
      const int id = view_->model->id(row);
      const QString key =
          "from/" + QString::fromLatin1(QUrl::toPercentEncoding(baseName(trash, id)));
      const QString from = origins.value(key).toString();
      int target = -1;
      for (int i : shown)
        if (!from.isEmpty() && folderPath(i) == from && cb_.can_hold(i)) target = i;
      if (target < 0 || target == trash) {
        ++unknown;
        continue;
      }
      back[target] << id;
      origins.remove(key);
    }
    int moved = 0;
    for (auto it = back.cbegin(); it != back.cend(); ++it) {
      for (int id : it.value()) moved += cb_.move(trash, id, it.key());
      refresh(it.key());
    }
    refresh(trash);
    say(unknown == 0 ? QString("%1 messages back where they were").arg(moved)
                     : QString("%1 messages back; %2 stay: where they came from is unknown")
                           .arg(moved)
                           .arg(unknown));
  }

  // Special > Purge Messages: the messages chosen in Trash go for good.
  void purgeSelected() {
    const int trash = folderNamed("Trash");
    if (!view_ || folderOf(view_) != trash) {
      say("Purge Messages works on messages in Trash");
      return;
    }
    const QList<int> rows = selectedRows();
    if (rows.isEmpty()) return;
    if (QMessageBox::question(&window_, "Purge Messages",
                              QString("Remove %1 messages for good?").arg(rows.size())) !=
        QMessageBox::Yes)
      return;
    QSettings origins(originsPath(), QSettings::IniFormat);
    QVector<int> ids;
    for (int row : rows) ids << view_->model->id(row);
    int gone = 0;
    for (int id : ids) {
      origins.remove("from/" + QString::fromLatin1(QUrl::toPercentEncoding(baseName(trash, id))));
      gone += cb_.purge(trash, id);
    }
    cb_.commit(trash);
    refresh(trash);
    say(QString("%1 messages removed for good").arg(gone));
    logf("purge: %d of %d", gone, int(ids.size()));
  }

  // Special > Compact Mailboxes: a Maildir has no gaps to close, as
  // Eudora's files had; what it may keep is files left half-written in tmp/
  // by a program that died, gone after 36 hours as the Maildir rules say.
  void compactMailboxes() {
    const QString root = qEnvironmentVariableIsSet("HYADES_MAIL")
                             ? qEnvironmentVariable("HYADES_MAIL")
                             : QDir::homePath() + "/Mail";
    const QDateTime old = QDateTime::currentDateTime().addSecs(-36 * 3600);
    int removed = 0;
    QDirIterator dirs(root, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                      QDirIterator::Subdirectories);
    while (dirs.hasNext()) {
      const QString dir = dirs.next();
      if (QFileInfo(dir).fileName() != "tmp") continue;
      const QDir maildir = QFileInfo(dir).dir();
      if (!maildir.exists("cur") || !maildir.exists("new")) continue;
      for (const QFileInfo &f : QDir(dir).entryInfoList(QDir::Files | QDir::NoSymLinks))
        if (f.lastModified() < old && QFile::remove(f.filePath())) ++removed;
    }
    logf("compact: %d files left in tmp/ removed", removed);
    say(removed == 0 ? QString("Mailboxes compact: nothing to do")
                     : QString("Mailboxes compact: %1 half-written files removed").arg(removed));
  }

  // Special > Forget Passwords: the personalities' passwords leave memory,
  // and gpg-agent forgets the passphrase of the accounts file: the next task
  // that needs them asks again.
  void forgetPasswords() {
    if (check_timer_ && check_timer_->isActive()) {
      say("Checking mail: forget the passwords when it is done");
      return;
    }
    if (send_timer_ && send_timer_->isActive()) {
      say("Sending: forget the passwords when it is done");
      return;
    }
    for (Account &a : accounts_) {
      a.password.clear();
      a.smtp_password.clear();
    }
    account_ready_ = false;
    // Asked without waiting: a gpg-agent that hangs must not hang the window.
    auto *agent = new QProcess(&window_);
    const auto told = std::make_shared<bool>(false);
    const auto tell = [this, agent, told](bool reloaded) {
      if (*told) return;
      *told = true;
      logf("forget passwords: gpg-agent %s", reloaded ? "reloaded" : "not reached");
      say(reloaded ? "Passwords forgotten: the passphrase will be asked again"
                   : "Passwords forgotten here; gpg-agent may still remember the passphrase");
      agent->deleteLater();
    };
    QObject::connect(agent, &QProcess::finished, &window_,
                     [agent, tell](int code, QProcess::ExitStatus status) {
                       tell(status == QProcess::NormalExit && code == 0);
                     });
    QObject::connect(agent, &QProcess::errorOccurred, &window_,
                     [tell](QProcess::ProcessError error) {
                       if (error == QProcess::FailedToStart) tell(false);
                     });
    QTimer::singleShot(5000, agent, [agent, tell] {
      if (agent->state() == QProcess::NotRunning) return;
      agent->kill();
      tell(false);
    });
    agent->start("gpg-connect-agent", {"reloadagent", "/bye"});
  }

  void emptyTrash() {
    const int trash = folderNamed("Trash");
    if (trash < 0) return;
    if (warn_trash_ &&
        QMessageBox::question(&window_, "Empty Trash",
                              "Remove every message in Trash for good?") !=
            QMessageBox::Yes)
      return;
    if (delete_saved_) forgetSavedAttachments(trash);
    const int removed = cb_.empty(trash);
    QFile::remove(originsPath());
    refresh(trash);
    window_.statusBar()->showMessage(
        QString("Trash emptied: %1 messages").arg(removed), 4000);
    logf("empty trash: %d messages", removed);
  }

  // ------- PGP and the Address Book -------

  // A person, or a group when the address holds several addresses or
  // nicknames, comma-separated; only a single address carries a key.
  struct Contact {
    QString name, address, fingerprint;
    bool verified = false;
    QString nickname;        // what can be written in To, Cc and Bcc instead
    bool recipient = false;  // on the Recipient List
  };

  QString bookPath() const {
    return QString::fromLocal8Bit(qgetenv("HOME")) +
           "/.local/share/Hyades/addressbook";
  }

  void loadBook() {
    contacts_.clear();
    QFile file(bookPath());
    if (!file.open(QIODevice::ReadOnly)) return;
    for (const QByteArray &line : file.readAll().split('\n')) {
      const QList<QByteArray> cells = line.split('\t');
      if (cells.size() != 4 && cells.size() != 6) continue;  // 4: before nicknames
      contacts_ << Contact{QString::fromUtf8(cells[0]),
                           QString::fromUtf8(cells[1]),
                           QString::fromUtf8(cells[2]), cells[3] == "verified",
                           cells.size() == 6 ? QString::fromUtf8(cells[4]) : QString(),
                           cells.size() == 6 && cells[5] == "recipient"};
    }
  }

  void saveBook() {
    QDir().mkpath(QFileInfo(bookPath()).path());
    QSaveFile file(bookPath());
    if (file.open(QIODevice::WriteOnly)) {
      for (const Contact &c : contacts_)
        file.write((c.name + '\t' + c.address + '\t' + c.fingerprint + '\t' +
                    (c.verified ? "verified" : "unverified") + '\t' + c.nickname +
                    '\t' + (c.recipient ? "recipient" : "") + '\n')
                       .toUtf8());
      if (file.commit()) return;
    }
    logf("ERR address book: cannot write %s", qPrintable(bookPath()));
  }

  // ------- Nicknames and the Recipient List

  // The items of an address list: commas or line ends between them.
  static QStringList listItems(const QString &text) {
    QStringList items;
    for (const QString &line : text.split('\n'))
      for (const QString &item : line.split(','))
        if (!item.trimmed().isEmpty()) items << item.trimmed();
    return items;
  }

  // The local entry with this nickname, any case, or -1.
  int nicknamed(const QString &nick) const {
    if (nick.isEmpty()) return -1;
    for (int i = 0; i < contacts_.size(); ++i)
      if (contacts_[i].nickname.compare(nick, Qt::CaseInsensitive) == 0) return i;
    return -1;
  }

  // What an entry puts on a line: its nickname, else its name and address.
  static QString entryText(const Contact &c) {
    if (!c.nickname.isEmpty()) return c.nickname;
    return c.name.isEmpty() || c.address.contains(',') ? c.address
                                                      : c.name + " <" + c.address + ">";
  }

  // The name an entry is shown by in the Recipient List menus.
  static QString entryLabel(const Contact &c) {
    return !c.nickname.isEmpty() ? c.nickname : !c.name.isEmpty() ? c.name : c.address;
  }

  // An address list with every nickname replaced by its addresses, nested
  // groups too; a nickname met twice goes once. False with the first item that
  // is neither an address nor a nickname in *unknown.
  bool expandList(const QString &text, QStringList *out, QString *unknown,
                  QSet<QString> *seen) const {
    for (const QString &item : listItems(text)) {
      if (item.contains('@')) {
        *out << item;
        continue;
      }
      const int at = nicknamed(item);
      if (at < 0) {
        *unknown = item;
        return false;
      }
      if (seen->contains(item.toLower())) continue;
      *seen << item.toLower();
      const Contact &c = contacts_[at];
      const QStringList inner = listItems(c.address);
      if (inner.size() == 1 && inner[0].contains('@') && !inner[0].contains('<') &&
          !c.name.isEmpty())
        *out << c.name + " <" + inner[0] + ">";
      else if (!expandList(c.address, out, unknown, seen))
        return false;
    }
    return true;
  }

  // The sheet with the nicknames of its To, Cc and Bcc lines expanded, each
  // address once. False, with *unknown, when an item is no address and no
  // nickname.
  bool expandSheet(QString *text, QString *unknown) {
    loadBook();
    QStringList lines = text->split('\n');
    for (QString &line : lines) {
      if (line.trimmed().isEmpty()) break;  // the body begins
      const QString name = line.section(':', 0, 0).trimmed().toLower();
      if (name != "to" && name != "cc" && name != "bcc") continue;
      QStringList found;
      QSet<QString> seen;
      if (!expandList(line.section(':', 1), &found, unknown, &seen)) return false;
      QStringList once;
      QSet<QString> have;
      for (const QString &item : found) {
        const QString key =
            (item.contains('<') ? item.section('<', 1).section('>', 0, 0) : item)
                .trimmed()
                .toLower();
        if (have.contains(key)) continue;
        have << key;
        once << item;
      }
      line = line.section(':', 0, 0) + ": " + once.join(", ");
    }
    *text = lines.join('\n');
    return true;
  }

  QHash<QString, PgpKey> keyring() const {
    std::string error;
    QHash<QString, PgpKey> keys;
    for (const PgpKey &key : pgp_keys(&error))
      keys.insert(QString::fromStdString(key.fingerprint), key);
    if (!error.empty()) logf("ERR keys: %s", error.c_str());
    return keys;
  }

  QTableWidget *table(const QStringList &headers) {
    auto *widget = new QTableWidget(0, headers.size());
    widget->setHorizontalHeaderLabels(headers);
    widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->setSelectionMode(QAbstractItemView::SingleSelection);
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    widget->verticalHeader()->hide();
    widget->horizontalHeader()->setStretchLastSection(true);
    widget->setShowGrid(false);
    return widget;
  }

  void fill(QTableWidget *widget, int row, const QStringList &cells) {
    for (int column = 0; column < cells.size(); ++column)
      widget->setItem(row, column, new QTableWidgetItem(cells[column]));
  }

  // ------- File > Import: other programs' mail, copied into new mailboxes
  // under Local > Imported; vCards into the Address Book. Sources only read.

  struct ImportSource {
    QString label, kind, path, dest;
    bool checked;
  };

  static QList<ImportSource> thunderbirdSources() {
    QList<ImportSource> found;
    const QString home = QDir::homePath();
    QList<QPair<QString, QString>> profiles;  // name, directory
    for (const QString &root : {home + "/.thunderbird",
                                home + "/snap/thunderbird/common/.thunderbird",
                                home + "/.var/app/org.mozilla.Thunderbird/.thunderbird"}) {
      const QString ini = root + "/profiles.ini";
      if (!QFileInfo::exists(ini)) continue;
      QSettings s(ini, QSettings::IniFormat);
      for (const QString &group : s.childGroups()) {
        if (!group.startsWith("Profile")) continue;
        s.beginGroup(group);
        const QString name = s.value("Name").toString();
        QString path = s.value("Path").toString();
        if (s.value("IsRelative", 1).toInt() == 1) path = root + "/" + path;
        s.endGroup();
        if (QFileInfo(path).isDir()) profiles << qMakePair(name, path);
      }
    }
    for (const auto &profile : profiles) {
      const QString top = profiles.size() > 1 ? "Imported/Thunderbird " + profile.first
                                              : QString("Imported/Thunderbird");
      for (const QString &where : {QString("Mail"), QString("ImapMail")}) {
        const QDir dir(profile.second + "/" + where);
        for (const QString &account :
             dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
          if (account == "smart mailboxes") continue;  // views, no mail
          const bool imap = where == "ImapMail";
          found << ImportSource{
              QString("Thunderbird %1: %2%3")
                  .arg(profile.first, account, imap ? ", a copy of an IMAP server" : ""),
              "T", dir.filePath(account), top + "/" + account, !imap};
        }
      }
    }
    return found;
  }

  void importDialog() {
    if (import_timer_ && import_timer_->isActive()) {
      if (QMessageBox::question(&window_, "Import",
                                "An import is running. Stop it?\n\nWhat it has "
                                "copied so far stays under Local > Imported.") ==
          QMessageBox::Yes) {
        gd_import_cancel();
        logf("import: stopped by the user");
      }
      return;
    }
    QDialog dialog(&window_);
    dialog.setWindowTitle("Import Mail and Addresses");
    dialog.resize(620, 380);
    auto *v = new QVBoxLayout(&dialog);
    v->addWidget(new QLabel(
        "Copied into new mailboxes under Local > Imported; the originals stay as they are."));
    auto *list = new QListWidget;
    QList<ImportSource> sources = thunderbirdSources();
    const auto show = [list](const ImportSource &s, int index) {
      auto *item = new QListWidgetItem(s.label, list);
      item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
      item->setCheckState(s.checked ? Qt::Checked : Qt::Unchecked);
      item->setData(Qt::UserRole, index);
    };
    for (int i = 0; i < sources.size(); ++i) show(sources[i], i);
    if (sources.isEmpty()) {
      auto *none = new QListWidgetItem("No other mail program found here", list);
      none->setFlags(Qt::NoItemFlags);
      none->setData(Qt::UserRole, -1);
    }
    v->addWidget(list);
    v->addWidget(new QLabel("Advanced: pick the files yourself"));
    auto *row = new QHBoxLayout;
    auto *mbox = new QPushButton("Mbox Files...");
    auto *maildir = new QPushButton("Maildir...");
    auto *eudora = new QPushButton("Eudora Folder...");
    auto *vcard = new QPushButton("vCard Files...");
    for (QPushButton *b : {mbox, maildir, eudora, vcard}) row->addWidget(b);
    row->addStretch();
    v->addLayout(row);
    const auto added = [&](const ImportSource &s) {
      sources << s;
      show(s, sources.size() - 1);
    };
    QObject::connect(mbox, &QPushButton::clicked, &dialog, [&] {
      for (const QString &path : QFileDialog::getOpenFileNames(&dialog, "Mbox Files"))
        added({"Mbox: " + path, "M", path, "Imported/" + QFileInfo(path).completeBaseName(),
               true});
    });
    QObject::connect(maildir, &QPushButton::clicked, &dialog, [&] {
      const QString path = QFileDialog::getExistingDirectory(&dialog, "Maildir");
      if (!path.isEmpty())
        added({"Maildir: " + path, "D", path, "Imported/" + QFileInfo(path).fileName(), true});
    });
    QObject::connect(eudora, &QPushButton::clicked, &dialog, [&] {
      const QString path = QFileDialog::getExistingDirectory(&dialog, "Eudora Mail Folder");
      if (!path.isEmpty()) added({"Eudora: " + path, "E", path, "Imported/Eudora", true});
    });
    QObject::connect(vcard, &QPushButton::clicked, &dialog, [&] {
      for (const QString &path : QFileDialog::getOpenFileNames(
               &dialog, "vCard Files", QString(), "vCard (*.vcf *.vcard);;All files (*)"))
        added({"Address Book: " + path, "V", path, "", true});
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Import");
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    v->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;

    QByteArray config;
    int jobs = 0, cards = 0;
    for (int i = 0; i < list->count(); ++i) {
      const QListWidgetItem *item = list->item(i);
      const int index = item->data(Qt::UserRole).toInt();
      if (index < 0 || item->checkState() != Qt::Checked) continue;
      const ImportSource &s = sources[index];
      if (s.kind == "V") {
        cards += importCards(s.path);
        continue;
      }
      config += (s.kind + '\t' + s.path + '\t' + s.dest + '\n').toUtf8();
      ++jobs;
    }
    if (cards > 0) {
      saveBook();
      refreshBook();
      say(QString("Address Book: %1 addresses imported").arg(cards));
    }
    if (jobs == 0) return;
    import_count_ = import_skipped_ = import_problems_ = 0;
    importState(QString("Started, %1 sources").arg(jobs));
    if (task_front_) openTasks();
    gd_import_start(config.constData(), config.size());
    if (!import_timer_) {
      import_timer_ = new QTimer(&window_);
      QObject::connect(import_timer_, &QTimer::timeout, &window_, [this] { pollImport(); });
    }
    import_timer_->start(300);
  }

  // The Import line of Task Status, there again if the list was cleared.
  void importState(const QString &state) {
    for (Task &t : tasks_)
      if (t.id == -2) {
        t.state = state;
        refreshTasks();
        return;
      }
    tasks_ << Task{-2, "Import", "Local > Imported", state};
    refreshTasks();
  }

  void pollImport() {
    QByteArray buffer(64 * 1024, 0);
    int running = 0;
    const int got = gd_import_poll(buffer.data(), buffer.size(), &running);
    QString now;
    for (const QByteArray &line : buffer.left(got).split('\n')) {
      const QList<QByteArray> cells = line.split('\t');
      if (line.isEmpty()) continue;
      if (line[0] == '#' && cells.size() > 2) {
        now = QString("%1 messages, in %2").arg(import_count_ + cells[1].toInt())
                  .arg(QString::fromUtf8(cells[2]));
      } else if (line[0] == '+' && cells.size() > 2) {
        logf("import: %s, %s messages", cells[1].constData(), cells[2].constData());
      } else if (line[0] == '!') {
        ++import_problems_;
      } else if (line[0] == '=' && cells.size() > 2) {
        import_count_ += cells[1].toInt();
        import_skipped_ += cells[2].toInt();
        now = QString("%1 messages").arg(import_count_);
      }
    }
    if (!now.isEmpty()) importState(now);
    if (running) return;
    import_timer_->stop();
    QString done = QString("Done: %1 messages").arg(import_count_);
    if (import_skipped_ > 0) done += QString(", %1 skipped").arg(import_skipped_);
    if (import_problems_ > 0) done += QString(", %1 problems in the log").arg(import_problems_);
    importState(done);
    say("Import " + done.left(1).toLower() + done.mid(1));
    rereadFolders(true);
  }

  // The names and addresses of a vCard file into the Address Book, an
  // address already there left alone. Returns how many were added.
  int importCards(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      say("Cannot read " + path);
      return 0;
    }
    QStringList lines;
    for (QByteArray raw : file.readAll().split('\n')) {
      if (raw.endsWith('\r')) raw.chop(1);
      if ((raw.startsWith(' ') || raw.startsWith('\t')) && !lines.isEmpty())
        lines.last() += QString::fromUtf8(raw.mid(1));  // folded
      else
        lines << QString::fromUtf8(raw);
    }
    QSet<QString> known;
    for (const Contact &c : contacts_)
      for (const QString &a : listItems(c.address)) known << a.toLower();
    int added = 0;
    QString name;
    QStringList addresses;
    for (const QString &line : lines) {
      const int colon = line.indexOf(':');
      const QString key = colon < 0 ? line.toUpper() : line.left(colon).toUpper();
      const QString value = colon < 0 ? QString() : line.mid(colon + 1).trimmed();
      const QString field = key.section(';', 0, 0).section('.', -1);
      if (key == "BEGIN" && value.compare("VCARD", Qt::CaseInsensitive) == 0) {
        name.clear();
        addresses.clear();
      } else if (field == "FN") {
        name = value;
        name.replace("\\,", ",").replace("\\;", ";").replace("\\\\", "\\");
      } else if (field == "EMAIL" && value.contains('@')) {
        addresses << value;
      } else if (key == "END" && value.compare("VCARD", Qt::CaseInsensitive) == 0) {
        for (const QString &a : addresses) {
          if (known.contains(a.toLower())) continue;
          known << a.toLower();
          contacts_ << Contact{name.isEmpty() ? a : name, a, "", false};
          ++added;
        }
      }
    }
    logf("import: %d addresses from %s", added, qPrintable(path));
    return added;
  }

  void refreshBook() {
    if (!book_table_ || !book_loaded_) return;
    const auto keys = keyring();
    book_table_->setRowCount(contacts_.size() + remote_.size());
    for (int i = 0; i < contacts_.size(); ++i) {
      const Contact &c = contacts_[i];
      const auto key = keys.constFind(c.fingerprint);
      const bool have = key != keys.constEnd();
      const bool group = c.address.contains(',') || !c.address.contains('@');
      fill(book_table_, i,
           {"Local", c.nickname, c.name, c.address, c.recipient ? "yes" : "",
            c.fingerprint, group ? "" : c.verified ? "verified" : "unverified",
            group ? "" : have ? QString::fromStdString(key->validity) : "not in keyring",
            have ? QString::fromStdString(key->expires) : ""});
      // Bold, as in Eudora: on the Recipient List.
      for (int column = 0; column < book_table_->columnCount() && c.recipient; ++column) {
        QFont font = book_table_->item(i, column)->font();
        font.setBold(true);
        book_table_->item(i, column)->setFont(font);
      }
    }
    for (int i = 0; i < remote_.size(); ++i)
      fill(book_table_, contacts_.size() + i,
           {remote_[i].book, "", remote_[i].name, remote_[i].address, "", "", "", "", ""});
  }

  void loadRemote() {
    QByteArray buffer(1 << 24, Qt::Uninitialized);
    const int n = cb_.book_list(0, buffer.data(), buffer.size());
    remote_.clear();
    for (const QByteArray &line : buffer.left(n).split('\n')) {
      const QList<QByteArray> cells = line.split('\t');
      if (cells.size() == 4)
        remote_ << RemoteContact{QString::fromUtf8(cells[0]),
                                 QString::fromUtf8(cells[1]),
                                 QString::fromUtf8(cells[2]),
                                 QString::fromUtf8(cells[3])};
    }
    std::sort(remote_.begin(), remote_.end(),
              [](const RemoteContact &a, const RemoteContact &b) {
                return a.name.localeAwareCompare(b.name) < 0;
              });
  }

  const Account *bookNamed(const QString &name) const {
    for (const Account &b : books_)
      if (b.name == name) return &b;
    return nullptr;
  }

  // op S, P or D; the password stays last, as it may hold anything.
  QByteArray bookLine(const QString &op, const Account &b, const QString &resource,
                      const QString &name, const QString &address) const {
    return (op + '\t' + b.name + '\t' + b.book_url + '\t' + b.user + '\t' +
            resource + '\t' + name + '\t' + address + '\t' + b.password + '\n')
        .toUtf8();
  }

  bool runBooks(const QByteArray &config) {
    if (!online("the address books")) return false;
    if (book_timer_ && book_timer_->isActive()) {
      say("Already working on the address books");
      return false;
    }
    if (!book_timer_) {
      book_timer_ = new QTimer(&window_);
      QObject::connect(book_timer_, &QTimer::timeout, &window_,
                       [this] { pollBooks(); });
    }
    cb_.book_start(config.constData(), config.size());
    book_timer_->start(200);
    return true;
  }

  void pollBooks() {
    QByteArray buffer(64 * 1024, 0);
    int running = 0;
    const int got = cb_.book_poll(buffer.data(), buffer.size(), &running);
    for (const QByteArray &line : buffer.left(got).split('\n')) {
      if (line.isEmpty()) continue;
      if (line[0] == '!') {
        logf("ERR address book: %s", line.constData() + 2);
        tasks_ << Task{0, "Address Book", "",
                       "Failed: " + QString::fromUtf8(line.mid(2))};
        refreshTasks();
        noteTaskError("Address Book", "", QString::fromUtf8(line.mid(2)));
        say("Address book: " + QString::fromUtf8(line.mid(2)));
      } else if (line[0] == '+') {
        const QList<QByteArray> cells = line.split('\t');
        if (cells.size() > 2)
          logf("address book: %s, %s fetched", cells[1].constData(),
               cells[2].constData());
        if (cells.size() > 1 && QString::fromUtf8(cells[1]) == trying_book_.name)
          trying_book_ok_ = true;
      }
    }
    if (running) return;
    book_timer_->stop();
    finishNewBook();
    loadRemote();
    refreshBook();
  }

  // A new address book is kept only once its first synchronization worked.
  void finishNewBook() {
    if (trying_book_.name.isEmpty()) return;
    const Account book = trying_book_;
    const bool worked = trying_book_ok_;
    trying_book_ = Account();
    trying_book_ok_ = false;
    if (worked) {
      books_ << book;
      if (saveAccount()) {
        say("Added " + book.name);
        return;
      }
      books_.removeLast();
    }
    QDir(dataPath("books/" + book.name)).removeRecursively();
    logf("ERR address book: %s not added", qPrintable(book.name));
  }

  void syncBooks() {
    unlock([this](bool) {
      if (unlocking_) return;
      if (books_.isEmpty()) {
        say("No address books yet: Tools > Add Addressbook");
        return;
      }
      QByteArray config;
      for (const Account &b : books_) config += bookLine("S", b, "", "", "");
      say("Synchronizing the address books...");
      runBooks(config);
    });
  }

  void addAddressBook() {
    unlock([this](bool) {
      if (unlocking_) return;
      if (QFile::exists(accountPath()) && !account_ready_) return;
      account_ready_ = true;
      QDialog dialog(&window_);
      dialog.setWindowTitle("Add Addressbook");
      auto *form = new QFormLayout(&dialog);
      auto *name = new QLineEdit;
      auto *url = new QLineEdit;
      url->setPlaceholderText("https://example.org/dav/addressbooks/me/default/");
      auto *user = new QLineEdit;
      auto *password = new QLineEdit;
      password->setEchoMode(QLineEdit::Password);
      form->addRow("Name:", name);
      form->addRow("CardDAV URL:", url);
      form->addRow("User Name:", user);
      form->addRow("Password:", password);
      auto *buttons = new QDialogButtonBox(
          QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
      form->addRow(buttons);
      QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
      QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
      if (dialog.exec() != QDialog::Accepted) return;
      Account b;
      b.name = name->text().trimmed();
      b.book_url = url->text().trimmed();
      b.user = user->text().trimmed();
      b.password = password->text();
      if (b.name.isEmpty() || b.name == "Local" || b.name.startsWith('.') ||
          b.name.contains('/')) {
        say("That name cannot be used for an address book");
        return;
      }
      if (bookNamed(b.name)) {
        say("There is already an address book called " + b.name +
            ": remove it first with Tools > Remove Addressbook");
        return;
      }
      if (!b.book_url.startsWith("https://")) {
        say("The address must begin with https://");
        return;
      }
      if (book_timer_ && book_timer_->isActive()) {
        say("Already working on the address books");
        return;
      }
      trying_book_ = b;
      trying_book_ok_ = false;
      if (!runBooks(bookLine("S", b, "", "", ""))) {
        trying_book_ = Account();
        return;
      }
      say("Synchronizing " + b.name + "...");
    });
  }

  void removeAddressBook() {
    unlock([this](bool) {
      if (unlocking_ || books_.isEmpty()) {
        if (!unlocking_) say("There are no address books");
        return;
      }
      QStringList names;
      for (const Account &b : books_) names << b.name;
      bool ok = false;
      const QString chosen = QInputDialog::getItem(
          &window_, "Remove Addressbook",
          "Remove from this computer (the server keeps it):", names, 0, false, &ok);
      if (!ok) return;
      books_.removeAt(names.indexOf(chosen));
      saveAccount();
      QDir(dataPath("books/" + chosen)).removeRecursively();
      loadRemote();
      refreshBook();
      say("Removed " + chosen);
    });
  }

  // New and Edit: row < 0 is new. A remote row is written to its server.
  // Eudora's entry: nickname, full name, addresses or nicknames, the
  // Recipient List. A CardDAV book takes a name and one address only.
  // Self: the entry's own row, whose nickname it may keep; taken: a nickname
  // already in use is the caller's to settle.
  bool contactDialog(Contact *c, QString *book, bool is_new, const QString &title,
                     int self, bool taken = false) {
    QDialog dialog(&window_);
    dialog.setWindowTitle(title);
    auto *form = new QFormLayout(&dialog);
    auto *nick = new QLineEdit(c->nickname);
    auto *name = new QLineEdit(c->name);
    auto *addresses = new QPlainTextEdit(listItems(c->address).join('\n'));
    addresses->setTabChangesFocus(true);
    addresses->setMinimumHeight(addresses->fontMetrics().height() * 5);
    auto *recipient = new QCheckBox("Put it on the Recipient List");
    recipient->setChecked(c->recipient);
    auto *where = new QComboBox;
    where->addItem("Local");
    for (const Account &b : books_) where->addItem(b.name);
    where->setCurrentText(*book);
    where->setEnabled(is_new);
    form->addRow("Nickname:", nick);
    form->addRow("Full Name:", name);
    form->addRow("Addresses or nicknames,\none per line:", addresses);
    form->addRow(recipient);
    form->addRow("Address Book:", where);
    const auto local = [nick, recipient, where] {
      const bool on = where->currentText() == "Local";
      nick->setEnabled(on);
      recipient->setEnabled(on);
    };
    QObject::connect(where, &QComboBox::currentTextChanged, &dialog, local);
    local();
    auto *buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    while (dialog.exec() == QDialog::Accepted) {
      const QStringList items = listItems(addresses->toPlainText());
      const QString n = nick->text().trimmed();
      const bool on_server = where->currentText() != "Local";
      QString wrong;
      if (items.isEmpty())
        wrong = "Write at least one address.";
      else if (on_server && (items.size() != 1 || !items[0].contains('@')))
        wrong = "A server's address book takes one address.";
      else if (!on_server && (n.contains(',') || n.contains('@')))
        wrong = "A nickname has no comma and no @.";
      else if (!on_server && !taken && nicknamed(n) >= 0 && nicknamed(n) != self)
        wrong = "The nickname " + n + " is taken.";
      for (const QString &item : items)
        if (wrong.isEmpty() && !item.contains('@') &&
            (nicknamed(item) < 0 || nicknamed(item) == self))
          wrong = "\"" + item + "\" is not an address, nor another entry's nickname.";
      if (!wrong.isEmpty()) {
        QMessageBox::warning(&dialog, title, wrong);
        continue;
      }
      c->nickname = on_server ? QString() : n;
      c->name = name->text().trimmed();
      c->address = items.join(", ");
      c->recipient = !on_server && recipient->isChecked();
      *book = where->currentText();
      return true;
    }
    return false;
  }

  void editContact(int row) {
    const bool is_new = row < 0;
    const bool is_remote = row >= contacts_.size();
    Contact c;
    QString book = "Local";
    if (is_remote) {
      const RemoteContact &r = remote_[row - contacts_.size()];
      c.name = r.name;
      c.address = r.address;
      book = r.book;
    } else if (!is_new) {
      c = contacts_[row];
    }
    if (!contactDialog(&c, &book, is_new, is_new ? "New Entry" : "Edit Entry",
                       is_new || is_remote ? -1 : row))
      return;
    if (book != "Local") {
      const Account *b = bookNamed(book);
      if (b) runBooks(bookLine(
          "P", *b, is_new ? "" : remote_[row - contacts_.size()].resource, c.name,
          is_new ? c.address : c.address + QChar(31) + remote_[row - contacts_.size()].address));
      return;
    }
    if (c.address.contains(',') || !c.address.contains('@')) {  // a group: no key
      c.fingerprint.clear();
      c.verified = false;
    }
    if (is_new) contacts_ << c;
    else contacts_[row] = c;
    saveBook();
    refreshBook();
  }

  // The composition window used last, if one is open.
  QMdiSubWindow *lastComposerWindow() {
    const QList<QMdiSubWindow *> order =
        mdi_.subWindowList(QMdiArea::ActivationHistoryOrder);
    for (int i = order.size() - 1; i >= 0; --i)
      if (composers_.contains(order[i])) return order[i];
    return nullptr;
  }

  // Appends to the To, Cc or Bcc line of a sheet.
  static void addToHeader(QTextEdit *text, const QString &field,
                          const QStringList &items) {
    QTextDocument *doc = text->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
      const QString line = b.text();
      if (line.trimmed().isEmpty()) break;
      if (line.section(':', 0, 0).trimmed().compare(field, Qt::CaseInsensitive) != 0)
        continue;
      QTextCursor cursor(b);
      cursor.movePosition(QTextCursor::EndOfBlock);
      const bool empty = line.section(':', 1).trimmed().isEmpty();
      cursor.insertText((empty ? (line.endsWith(' ') ? "" : " ") : ", ") + items.join(", "));
      return;
    }
    QTextCursor cursor(doc->begin());
    cursor.movePosition(QTextCursor::EndOfBlock);
    cursor.insertText("\n" + field + ": " + items.join(", "));
  }

  // The Address Book's To:, Cc: and Bcc: buttons: the selected entries on
  // that line of the message being written, or of a new one.
  void addressSelected(const QString &field) {
    if (!book_table_) return;
    QStringList items;
    QList<int> rows;
    for (const QModelIndex &index : book_table_->selectionModel()->selectedRows())
      rows << index.row();
    std::sort(rows.begin(), rows.end());
    for (int row : rows) {
      if (row < contacts_.size()) {
        items << entryText(contacts_[row]);
      } else if (row - contacts_.size() < remote_.size()) {
        const RemoteContact &r = remote_[row - contacts_.size()];
        items << (r.name.isEmpty() ? r.address : r.name + " <" + r.address + ">");
      }
    }
    if (items.isEmpty()) {
      say("Select the entries first");
      return;
    }
    QMdiSubWindow *sub = lastComposerWindow();
    if (!sub) {
      compose("", "", "");
      sub = lastComposerWindow();
      if (!sub) return;
    }
    addToHeader(composers_[sub].text, field, items);
    mdi_.setActiveSubWindow(sub);
  }

  void setRecipients(const QList<int> &rows, bool on) {
    int changed = 0;
    for (int row : rows)
      if (row >= 0 && row < contacts_.size() && contacts_[row].recipient != on) {
        contacts_[row].recipient = on;
        ++changed;
      }
    if (changed == 0) return;
    saveBook();
    refreshBook();
    say(QString("%1 %2 the Recipient List").arg(changed).arg(on ? "added to" : "removed from"));
  }

  void buildBook() {
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);
    QToolButton *fresh = barButton(bar, "New...");
    QToolButton *change = barButton(bar, "Edit...");
    QToolButton *mark = barButton(bar, "Mark Verified");
    QToolButton *unmark = barButton(bar, "Mark Unverified");
    QToolButton *remove = barButton(bar, "Remove");
    bar->addStretch();
    book_table_ = table({"Book", "Nickname", "Name", "Address", "Recipient List",
                         "Fingerprint", "Status", "Validity", "Expires"});
    book_table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    book_table_->setColumnWidth(0, 70);
    book_table_->setColumnWidth(1, 100);
    book_table_->setColumnWidth(2, 150);
    book_table_->setColumnWidth(3, 220);
    book_table_->setColumnWidth(4, book_table_->fontMetrics().horizontalAdvance("Recipient List") + 24);
    book_table_->setColumnWidth(5, 310);
    outer->addWidget(book_table_);
    auto *address_bar = new QHBoxLayout;
    for (const QString &field : {QString("To"), QString("Cc"), QString("Bcc")}) {
      auto *button = new QPushButton(field + ":");
      QObject::connect(button, &QPushButton::clicked, &window_,
                       [this, field] { addressSelected(field); });
      address_bar->addWidget(button);
    }
    address_bar->addStretch();
    outer->addLayout(address_bar);
    QObject::connect(book_table_, &QTableWidget::cellDoubleClicked, &window_,
                     [this](int, int) { addressSelected("To"); });
    book_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(book_table_, &QWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &at) {
                       QList<int> rows;
                       for (const QModelIndex &index :
                            book_table_->selectionModel()->selectedRows())
                         rows << index.row();
                       QMenu menu;
                       menu.addAction("Add to Recipient List",
                                      [this, rows] { setRecipients(rows, true); });
                       menu.addAction("Remove from Recipient List",
                                      [this, rows] { setRecipients(rows, false); });
                       menu.exec(book_table_->viewport()->mapToGlobal(at));
                     });
    auto setVerified = [this](bool verified) {
      const int row = book_table_->currentRow();
      if (row < 0 || row >= contacts_.size()) return;
      contacts_[row].verified = verified;
      logf("address book: %s marked %s",
           qPrintable(contacts_[row].address),
           verified ? "verified" : "unverified");
      saveBook();
      refreshBook();
    };
    QObject::connect(fresh, &QToolButton::clicked, &window_,
                     [this] { editContact(-1); });
    QObject::connect(change, &QToolButton::clicked, &window_, [this] {
      const int row = book_table_->currentRow();
      if (row >= 0) editContact(row);
    });
    QObject::connect(mark, &QToolButton::clicked, &window_,
                     [setVerified] { setVerified(true); });
    QObject::connect(unmark, &QToolButton::clicked, &window_,
                     [setVerified] { setVerified(false); });
    QObject::connect(remove, &QToolButton::clicked, &window_, [this] {
      const int row = book_table_->currentRow();
      if (row >= contacts_.size() && row < contacts_.size() + remote_.size()) {
        const RemoteContact c = remote_[row - contacts_.size()];
        const Account *b = bookNamed(c.book);
        if (b && QMessageBox::question(&window_, "Remove",
                                       "Remove " + c.name + " from the server's "
                                       "address book " + c.book + "?") ==
                     QMessageBox::Yes)
          runBooks(bookLine("D", *b, c.resource, "", ""));
        return;
      }
      if (row < 0 || row >= contacts_.size()) return;
      logf("address book: removed %s", qPrintable(contacts_[row].address));
      contacts_.removeAt(row);
      saveBook();
      refreshBook();
    });
    wazoo_.add("book", "Address Book", page, mdi_group_, tabIcon("book"));
  }

  void openBook() {
    wazoo_.show("book");  // reads the book when it opens (showing)
    refreshBook();
    book_table_->setFocus();
  }

  void refreshKeys() {
    if (!keys_table_) return;
    std::string error;
    const std::vector<PgpKey> keys = pgp_keys(&error);
    if (!error.empty()) logf("ERR keys: %s", error.c_str());
    keys_table_->setSortingEnabled(false);  // or rows move while being filled
    keys_table_->setRowCount(int(keys.size()));
    for (int i = 0; i < int(keys.size()); ++i)
      fill(keys_table_, i,
           {QString::fromStdString(keys[i].name),
            QString::fromStdString(keys[i].email),
            QString::fromStdString(keys[i].fingerprint),
            QString::fromStdString(keys[i].validity),
            QString::fromStdString(keys[i].expires),
            keys[i].secret ? "yes" : "",
            keys[i].x509 ? "X.509" : "OpenPGP"});
    keys_table_->setSortingEnabled(true);
  }

  QString keyBackupPath() const {
    return QString::fromLocal8Bit(qgetenv("HOME")) +
           "/.local/state/Hyades/removed-keys.asc";
  }

  // Public keys go to the backup first: no copy, no removal.
  int removeKeys(const QStringList &prints, bool allow_secret) {
    int removed = 0;
    QDir().mkpath(QFileInfo(keyBackupPath()).path());
    QFile backup(keyBackupPath());
    if (!backup.open(QIODevice::Append)) {
      logf("ERR keys: cannot write %s", qPrintable(keyBackupPath()));
      say("Nothing removed: the backup cannot be written");
      return 0;
    }
    for (const QString &print : prints) {
      std::string armored;
      std::string error = pgp_export(print.toStdString(), &armored);
      if (error.empty() &&
          backup.write(armored.data(), qint64(armored.size())) !=
              qint64(armored.size()))
        error = "backup failed";
      backup.flush();
      if (error.empty()) error = pgp_delete(print.toStdString(), allow_secret);
      if (error.empty()) {
        logf("keys: removed %s", qPrintable(print));
        ++removed;
      } else {
        logf("ERR keys: %s not removed: %s", qPrintable(print), error.c_str());
      }
    }
    refreshKeys();
    refreshBook();
    say(QString("Removed %1 of %2 keys; public copies in %3")
            .arg(removed)
            .arg(prints.size())
            .arg(keyBackupPath()));
    return removed;
  }

  void removeSelectedKey() {
    const int row = keys_table_ ? keys_table_->currentRow() : -1;
    if (row < 0) {
      say("Select a key, then Remove");
      return;
    }
    const QString print = keys_table_->item(row, 2)->text();
    const QString who = keys_table_->item(row, 0)->text();
    const bool secret = keys_table_->item(row, 5)->text() == "yes";
    const QString text =
        secret ? QString("%1 is one of YOUR SECRET KEYS.\n\n%2\n\nRemoving it "
                         "cannot be undone: mail encrypted to it can never be "
                         "read again, and the backup holds only the public "
                         "part. gpg-agent will ask you to confirm too.\n\n"
                         "Remove it?")
                     .arg(who, print)
               : QString("Remove the public key of %1?\n\n%2\n\nA copy goes to "
                         "%3.")
                     .arg(who, print, keyBackupPath());
    const auto answer =
        secret ? QMessageBox::warning(&window_, "Remove Key", text,
                                      QMessageBox::Yes | QMessageBox::No,
                                      QMessageBox::No)
               : QMessageBox::question(&window_, "Remove Key", text);
    if (answer == QMessageBox::Yes) removeKeys({print}, secret);
  }

  void openKeys() {
    if (keys_sub_) {
      mdi_.setActiveSubWindow(keys_sub_);
      refreshKeys();
      return;
    }
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);
    QObject::connect(barButton(bar, "Import"), &QToolButton::clicked, &window_,
                     [this] { importKeyFile(); });
    QObject::connect(barButton(bar, "Export"), &QToolButton::clicked, &window_,
                     [this] { exportKey(); });
    QObject::connect(barButton(bar, "Generate"), &QToolButton::clicked,
                     &window_, [this] { generateKey(); });
    QObject::connect(barButton(bar, "Remove"), &QToolButton::clicked, &window_,
                     [this] { removeSelectedKey(); });
    bar->addStretch();
    keys_table_ =
        table({"Name", "Address", "Fingerprint", "Validity", "Expires", "Secret", "Type"});
    keys_table_->setColumnWidth(0, 150);
    keys_table_->setColumnWidth(1, 190);
    keys_table_->setColumnWidth(2, 310);
    // "expired" sorts first; every other column sorts from its header.
    keys_table_->horizontalHeader()->setSortIndicator(3, Qt::AscendingOrder);
    outer->addWidget(keys_table_);
    keys_sub_ = child(page, "PGP Keys", keys_table_);
    keys_sub_->resize(900, 360);
    QObject::connect(keys_sub_, &QObject::destroyed, &window_, [this] {
      keys_sub_ = nullptr;
      keys_table_ = nullptr;
    });
    refreshKeys();
  }

  void say(const QString &text) {
    window_.statusBar()->showMessage(text, 6000);
  }

  void importKeyFile() {
    const QString path =
        QFileDialog::getOpenFileName(&window_, "Import PGP Key");
    if (path.isEmpty()) return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      say("Cannot read " + path);
      return;
    }
    const QByteArray data = file.readAll();
    std::string fingerprint;
    const std::string error = pgp_import(data.toStdString(), &fingerprint);
    if (!error.empty()) logf("ERR import: %s", error.c_str());
    say(error.empty() ? "Key imported: " + QString::fromStdString(fingerprint)
                      : "Not imported: " + QString::fromStdString(error));
    refreshKeys();
    refreshBook();
  }

  void exportKey() {
    if (!keys_table_ || keys_table_->currentRow() < 0) {
      openKeys();
      say("Select a key, then Export");
      return;
    }
    const QString print =
        keys_table_->item(keys_table_->currentRow(), 2)->text();
    const QString path = QFileDialog::getSaveFileName(
        &window_, "Export PGP Public Key", print + ".asc");
    if (path.isEmpty()) return;
    std::string armored;
    const std::string error = pgp_export(print.toStdString(), &armored);
    QSaveFile file(path);
    if (error.empty() && file.open(QIODevice::WriteOnly) &&
        file.write(armored.data(), qint64(armored.size())) ==
            qint64(armored.size()) &&
        file.commit()) {
      logf("exported public key %s", qPrintable(print));
      say("Exported to " + path);
      return;
    }
    logf("ERR export: %s", error.c_str());
    say("Not exported");
  }

  void generateKey() {
    bool ok = false;
    const QString id = QInputDialog::getText(
        &window_, "Generate Key Pair", "Name <address>:", QLineEdit::Normal, "",
        &ok);
    if (!ok || id.trimmed().isEmpty()) return;
    if (generating_) {
      say("Still generating a key");
      return;
    }
    generating_ = true;
    say("Generating the key: gpg-agent will ask for a passphrase");
    auto guard = alive_;
    const std::string who = id.trimmed().toStdString();
    std::thread([this, guard, who] {
      const std::string error = pgp_generate(who);
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (!guard->open) return;
      QMetaObject::invokeMethod(&window_, [this, error] {
        generating_ = false;
        if (!error.empty()) logf("ERR generate: %s", error.c_str());
        say(error.empty() ? "Key generated"
                          : "Not generated: " + QString::fromStdString(error));
        refreshKeys();
      }, Qt::QueuedConnection);
    }).detach();
  }

  // The message of the active window, or the one selected in the mailbox.
  bool currentMessage(int *folder, int *id) {
    QMdiSubWindow *active = mdi_.activeSubWindow();
    const auto open = messages_.constFind(active);
    if (open != messages_.constEnd()) {
      *folder = open->folder;
      *id = open->id;
      return true;
    }
    const int row = currentRow();
    if (row < 0) return false;
    *folder = view_->model->folder();
    *id = view_->model->id(row);
    return true;
  }

  void decryptCurrent() {
    const auto open = messages_.constFind(mdi_.activeSubWindow());
    if (open == messages_.constEnd()) {
      say("Open the message first");
      return;
    }
    char where[4096];
    const int len = cb_.path(open->folder, open->id, where, sizeof where);
    if (len <= 0) return;
    const QByteArray path(where, len);
    if (decrypting_.contains(path)) {
      say("Still decrypting: gpg-agent may be asking for the passphrase");
      return;
    }
    decrypting_ << path;
    say("Decrypting: gpg-agent may ask for a passphrase");
    logf("decrypt requested for message %d of folder %d", open->id, open->folder);
    // In a thread of its own: the pinentry may stay up as long as the user
    // leaves it, and the window stays usable meanwhile.
    QPointer<QPlainTextEdit> to(open->text);
    auto guard = alive_;
    std::thread([this, guard, path, to] {
      auto plain = std::make_shared<QByteArray>(1 << 24, Qt::Uninitialized);
      plain->truncate(qMax(0, gd_decrypt_file(path.constData(), path.size(),
                                              plain->data(), plain->size())));
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (!guard->open) {
        plain->fill('\0');
        return;
      }
      QMetaObject::invokeMethod(&window_, [this, path, to, plain] {
        decrypting_.remove(path);
        if (to) to->setPlainText(QString::fromUtf8(*plain));
        plain->fill('\0');  // the text must stay nowhere but in the window
      }, Qt::QueuedConnection);
    }).detach();
  }

  void verifyCurrent() {
    int folder = 0, id = 0;
    if (!currentMessage(&folder, &id)) return;
    const auto open = messages_.constFind(mdi_.activeSubWindow());
    if (open == messages_.constEnd()) {
      say("Open the message: its first line has the outcome");
      return;
    }
    const QString first = open->text->toPlainText().section('\n', 0, 0);
    say(first.startsWith("PGP: ") ? first : "No PGP in this message");
  }

  // A key never replaces the one recorded for an address.
  void record(const QString &name, const QString &address,
              const QString &print) {
    loadBook();
    for (Contact &c : contacts_) {
      if (c.address.compare(address, Qt::CaseInsensitive) != 0) continue;
      if (c.fingerprint == print) {
        say("Already in the Address Book: " + address);
        return;
      }
      logf("ERR address book: a different key for %s: recorded %s, offered %s",
           qPrintable(address), qPrintable(c.fingerprint), qPrintable(print));
      QMessageBox::warning(
          &window_, "A different key",
          QString("The Address Book has another key for %1.\n\nRecorded: %2\n"
                  "Offered:  %3\n\nIt may be a renewed key, or an "
                  "impersonation. The recorded key has been kept: compare "
                  "the fingerprints with the person, and remove the entry "
                  "if the new key is right.")
              .arg(address, c.fingerprint, print));
      return;
    }
    contacts_ << Contact{name, address, print, false};
    saveBook();
    logf("address book: added %s with key %s", qPrintable(address),
         qPrintable(print));
    say("Added to the Address Book, unverified: " + address);
    refreshBook();
  }

  void addKeyFrom(int folder, int id, bool online) {
    char sender[2048];
    const int n = cb_.sender(folder, id, sender, sizeof sender);
    const QStringList who = QString::fromUtf8(sender, n).split('\t');
    if (who.size() != 2 || who[1].isEmpty()) {
      say("This message has no sender's address");
      return;
    }
    const QString address = who[1];
    const QString name = who[0];
    std::string fingerprint, error;
    if (online) {
      // The network may take its time: in a thread of its own, the window
      // stays usable and the answer comes back to it.
      if (looking_up_.contains(address.toLower())) {
        say("Still looking up the key of " + address);
        return;
      }
      looking_up_ << address.toLower();
      say("Looking up the key of " + address +
          (keyserver_.isEmpty() ? QString() : " at " + keyserver_) + "...");
      auto guard = alive_;
      const std::string server = keyserver_.toStdString();
      std::thread([this, name, address, guard, server] {
        std::string found;
        const std::string why = pgp_locate(address.toStdString(), &found, server);
        std::lock_guard<std::mutex> lock(guard->mutex);
        if (!guard->open) return;
        QMetaObject::invokeMethod(
            &window_,
            [this, name, address, found, why] {
              looking_up_.remove(address.toLower());
              keyFound(name, address, found, why);
            },
            Qt::QueuedConnection);
      }).detach();
      return;
    }
    QByteArray buffer(1 << 22, Qt::Uninitialized);
    const int size = cb_.key_of(folder, id, buffer.data(), buffer.size());
    if (size == 0) {
      say("This message carries no key: try Look Up Sender's Key Online");
      return;
    }
    error = pgp_import(std::string(buffer.constData(), size), &fingerprint);
    keyFound(name, address, fingerprint, error);
  }

  void keyFound(const QString &name, const QString &address,
                const std::string &fingerprint, const std::string &error) {
    if (!error.empty()) {
      logf("ERR key of %s: %s", qPrintable(address), error.c_str());
      say("No key: " + QString::fromStdString(error));
      return;
    }
    if (!pgp_key_names(fingerprint, address.toStdString())) {
      logf("ERR key %s does not name %s", fingerprint.c_str(),
           qPrintable(address));
      QMessageBox::warning(
          &window_, "Key of someone else",
          QString("The key %1 does not name the sender, %2. It was not added "
                  "to the Address Book.")
              .arg(QString::fromStdString(fingerprint), address));
      refreshKeys();
      return;
    }
    record(name, address, QString::fromStdString(fingerprint));
    refreshKeys();
  }

  void addSendersKey(bool online) {
    int folder = 0, id = 0;
    if (currentMessage(&folder, &id)) addKeyFrom(folder, id, online);
  }

  // ------- Filters: filing by similarity (Mail_Filing), not rules -------

  struct Report {
    QString subject, from, to;
    int source, target, id;
    bool undone;
  };

  bool filingActive() const { return filing_on_; }

  // The mailboxes an account's mail may be filed into: its subscribed ones,
  // nothing inside an unsubscribed folder, and not In, Out, Sent, Drafts,
  // Junk and Trash, whose messages are not there for what they are about.
  // Account: its line in the tree.
  QList<int> filingBoxes(int account) {
    static const QStringList special{
        "in", "inbox", "out", "trash", "deleted items", "deleted messages",
        "papierkorb", QString::fromUtf8("gelöscht"), "sent", "sent items",
        "sent messages", "gesendet", "posta inviata", "drafts",
        QString::fromUtf8("entwürfe"), "bozze", "junk", "spam", "spamverdacht",
        "junk email", "junk e-mail", "junk mail"};
    QList<int> boxes;
    const int at = shown.indexOf(account);
    if (at < 0) return boxes;
    int hiding = -1;  // the depth of an unsubscribed folder, all it holds left out
    for (int k = at + 1; k < shown.size() && folders[shown[k]].depth > 0; ++k) {
      const int i = shown[k];
      if (hiding >= 0 && folders[i].depth > hiding) continue;
      hiding = -1;
      const QString name = folders[i].name;
      if (name.endsWith(" (unsubscribed)")) {
        hiding = folders[i].depth;
        continue;
      }
      const int role = cb_.role_of(i);
      if (cb_.has_box(i) && (role == 0 || role == RoleApart) &&
          !special.contains(name.toLower()))
        boxes << i;
    }
    return boxes;
  }

  // An account's In: a server's is its line in the tree, Local's is "In".
  int inOf(int account) const {
    if (cb_.has_box(account)) return account;
    const int at = shown.indexOf(account);
    for (int k = at + 1; at >= 0 && k < shown.size() && folders[shown[k]].depth > 0; ++k)
      if (folders[shown[k]].depth == 1 && folders[shown[k]].name == "In") return shown[k];
    return -1;
  }

  // One account's part of a request to Mail_Filing; messages, (folder, id),
  // are filed once its map has learnt what is in its mailboxes, junk too.
  QByteArray filingPart(int account, const QList<QPair<int, int>> &messages) {
    const QList<int> boxes = filingBoxes(account);
    if (boxes.isEmpty()) return {};
    QByteArray c = "A\n";
    for (int b : boxes) c += "F\t" + QByteArray::number(b) + '\n';
    const int in = inOf(account);
    if (in >= 0) c += "I\t" + QByteArray::number(in) + '\n';
    const int junk = junkFolder(account);
    if (junk >= 0) c += "J\t" + QByteArray::number(junk) + '\n';
    for (const auto &m : messages) {
      char where[4096];
      const int n = cb_.path(m.first, m.second, where, sizeof where);
      if (n <= 0 || n >= int(sizeof where)) continue;
      c += "C\t" + QByteArray::number(m.first) + '\t' + QByteArray::number(m.second) +
           '\t' + QByteArray(where, n) + '\n';
    }
    return c;
  }

  // Every account's map brought up to date, then these messages filed into
  // their own account's mailboxes. Asked: from a menu, so it says so. With
  // filters off and junk on, the maps learn and nothing is filed.
  void fileMail(const QList<QPair<int, int>> &messages, bool asked) {
    if (reorgActive()) {  // the mailboxes are being made anew
      if (asked) say("Filters wait for the reorganization to end");
      return;
    }
    if (!filingActive()) {
      if (asked) say("Filters are off: Tools > Filters > Active");
      if (!junkActive()) return;
    }
    QByteArray config = filingActive() ? "M\t1\n" : "M\t0\n";
    for (int i : shown) {
      if (folders[i].depth != 0) continue;
      QList<QPair<int, int>> mine;
      for (const auto &m : messages)
        if (accountOf(m.first) == i) mine << m;
      config += filingPart(i, mine);
    }
    if (config.size() <= 4) {
      if (asked) say("No mailbox to file into yet");
      return;
    }
    startFiling(config, asked);
  }

  // The maps learn what was moved by hand, a few seconds after the last move
  // so that a row of moves is one lesson.
  void relearn() {
    if (!filingActive() && !junkActive()) return;
    if (!relearn_timer_) {
      relearn_timer_ = new QTimer(&window_);
      relearn_timer_->setSingleShot(true);
      QObject::connect(relearn_timer_, &QTimer::timeout, &window_,
                       [this] { fileMail({}, false); });
    }
    relearn_timer_->start(5000);
  }

  // ------- Reorganization: an account's mailboxes made anew by the map -------
  //
  // Tools > Filters > Reorganize at Next Start: at the next start, and by
  // itself, the account's mailboxes (those reorgBoxes gives: not In, Sent,
  // Junk, Trash, Archive...) are emptied into as many new ones as asked, whose
  // groups and names the map finds alone (Mail_Filing, request R), and then
  // deleted. One step after another, each only once the one before is done,
  // the state in the settings under reorg/, so that a stop anywhere resumes:
  //   fetch   a check with the whole of the mailboxes, not the last 200;
  //   plan    the groups, the plan kept by Mail_Filing under the run's name;
  //   create  the new mailboxes, one server operation at a time;
  //   move    each message into its group's mailbox, a journal of it kept;
  //   flush   a check, which carries the moves to the server. The newest
  //           messages go last, after a flush of the others (reorgRound);
  //   delete  each old mailbox, only if the server says it is empty and
  //           nothing of ours waits for it (DELETE-EMPTY in mail_imap.adb):
  //           one that is not stays, with what it holds.
  // Filing waits meanwhile; junk on arrival goes on.

  // The mailboxes made anew: those mail is filed into, but the archives, by
  // their role or name and with all they hold: what is in them was put away.
  QList<int> reorgBoxes(int account) {
    static const QStringList archives{
        "archive", "archives", "archived", "archivio", "archivi", "archiv",
        "all mail", "tutti i messaggi", "alle nachrichten"};
    const QList<int> filed = filingBoxes(account);
    QList<int> boxes;
    const int at = shown.indexOf(account);
    int hiding = -1;  // the depth of an archive
    for (int k = at + 1; at >= 0 && k < shown.size() && folders[shown[k]].depth > 0; ++k) {
      const int i = shown[k];
      if (hiding >= 0 && folders[i].depth > hiding) continue;
      hiding = cb_.role_of(i) == RoleApart || archives.contains(folders[i].name.toLower())
                   ? folders[i].depth
                   : -1;
      if (hiding < 0 && filed.contains(i)) boxes << i;
    }
    return boxes;
  }

  struct ReorgMove {
    int folder;
    QByteArray file;
    int group;
  };


  QString reorgState() const {
    return QSettings("Hyades", "Hyades").value("reorg/state").toString();
  }

  bool reorgActive() const { return !reorgState().isEmpty(); }

  // The account's line in the tree, by the name it was asked for with.
  int reorgAccount() const {
    const QString persona =
        QSettings("Hyades", "Hyades").value("reorg/account").toString();
    for (int i : shown)
      if (folders[i].depth == 0 && folders[i].name == persona) return i;
    return -1;
  }

  // The account's personality, whose line in the tree may not be there yet
  // (never checked here); -1 when there is none of that name.
  int reorgRow() const {
    const QString persona =
        QSettings("Hyades", "Hyades").value("reorg/account").toString();
    for (int i = 0; i < accounts_.size(); ++i)
      if (i == 0 ? persona == "Dominant" : accounts_[i].name == persona) return i;
    return -1;
  }

  // Whether a check fetches all of row's mailboxes: while its account is
  // being reorganized, so that nothing is left on the server unseen.
  bool reorgWhole(int row) { return reorgActive() && reorgRow() == row; }

  QString placeOf(int folder) {
    char where[4096];
    const int n = cb_.place(folder, where, sizeof where);
    return QString::fromUtf8(where, qMax(0, n));
  }

  // The folder at a place ("persona<TAB>place"), -1 when it is gone.
  int folderAtPlace(const QString &place) {
    for (int i : shown)
      if (placeOf(i) == place) return i;
    return -1;
  }

  // The mailbox of this name right under the account, -1 when there is none.
  int reorgBox(const QString &name) {
    const int account = reorgAccount();
    const int at = shown.indexOf(account);
    for (int k = at + 1; at >= 0 && k < shown.size() && folders[shown[k]].depth > 0; ++k)
      if (folders[shown[k]].depth == 1 && folders[shown[k]].name == name &&
          cb_.has_box(shown[k]))
        return shown[k];
    return -1;
  }

  void reorgSet(const QString &state) {
    QSettings("Hyades", "Hyades").setValue("reorg/state", state);
    logf("reorganize: %s", qPrintable(state.isEmpty() ? QString("done") : state));
  }

  QString reorgJournal() const {
    return QDir::homePath() + "/.local/share/Hyades/som/reorg-" +
           QSettings("Hyades", "Hyades").value("reorg/run").toString() + ".log";
  }

  // Tools > Filters > Reorganize at Next Start.
  void askReorganize() {
    if (reorgActive()) {
      if (QMessageBox::question(&window_, "Reorganize",
                                "A reorganization is under way (" + reorgState() +
                                    "). Stop it? What is done stays done.",
                                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) ==
          QMessageBox::Yes) {
        reorgStop("stopped by hand");
      }
      return;
    }
    QStringList names;
    for (int i : shown)
      if (folders[i].depth == 0 && reorgBoxes(i).size() >= 2) names << folders[i].name;
    if (names.isEmpty()) {
      say("No account has two mailboxes to reorganize");
      return;
    }
    bool ok = true;
    const QString account =
        names.size() == 1 ? names.first()
                          : QInputDialog::getItem(&window_, "Reorganize", "Account:",
                                                  names, 0, false, &ok);
    if (!ok) return;
    const int count = QInputDialog::getInt(
        &window_, "Reorganize at Next Start",
        "At the next start, the mail of " + account +
            "'s mailboxes (not In, Sent, Junk, Trash, Drafts, Archive) goes into this "
            "many new mailboxes, grouped and named by the filters' map; the old ones "
            "are then deleted, on the server too, once it holds nothing in them.\n\n"
            "New mailboxes:",
        7, 2, 30, 1, &ok);
    if (!ok) return;
    QSettings o("Hyades", "Hyades");
    o.remove("reorg");
    o.setValue("reorg/account", account);
    o.setValue("reorg/count", count);
    o.setValue("reorg/run", QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"));
    o.setValue("reorg/state", "fetch");
    logf("reorganize: %s into %d mailboxes at the next start", qPrintable(account), count);
    say(QString("At the next start %1's mailboxes become %2 new ones").arg(account).arg(count));
  }

  void reorgStop(const QString &why) {
    logf("reorganize: stopped, %s", qPrintable(why));
    say("Reorganization stopped: " + why);
    QSettings o("Hyades", "Hyades");
    o.remove("reorg");
    reorg_moves_.clear();
    reorg_waiting_.clear();
    if (reorg_timer_) reorg_timer_->stop();
  }

  void reorgStart() {
    if (!reorgActive()) return;
    if (!reorg_timer_) {
      reorg_timer_ = new QTimer(&window_);
      QObject::connect(reorg_timer_, &QTimer::timeout, &window_, [this] { reorgTick(); });
    }
    logf("reorganize: resumes at %s", qPrintable(reorgState()));
    reorg_timer_->start(2000);
  }

  // A check of the account, all of it; false when it could not begin.
  void reorgCheck() {
    const int row = reorgRow();
    reorg_runs_ = check_runs_;
    reorg_waiting_ = "check";
    checkMail({row}, false);
  }

  // Whether the step we wait for is over; Failed says how it went.
  bool reorgOver(bool &failed) {
    failed = false;
    if ((check_timer_ && check_timer_->isActive()) || unlocking_ ||
        (filing_timer_ && filing_timer_->isActive()))
      return false;
    if (reorg_waiting_ == "plan") {
      failed = reorg_names_.isEmpty();
      return true;
    }
    if (check_runs_ == reorg_runs_) {  // never began: offline, or no passphrase
      failed = true;
      return true;
    }
    failed = reorg_waiting_ == "check" &&
             (check_errors_ > 0 || !check_rows_.contains(reorgRow()));
    return true;
  }

  void reorgTick() {
    const QString state = reorgState();
    if (state.isEmpty()) {
      reorg_timer_->stop();
      return;
    }
    if (QDateTime::currentMSecsSinceEpoch() < reorg_retry_at_) return;
    if (!account_ready_) {
      if (!unlocking_ && !reorg_unlock_asked_) {
        reorg_unlock_asked_ = true;
        unlock([](bool) {});
      }
      return;
    }
    const int account = reorgAccount();
    if (reorgRow() < 0 || (account < 0 && state != "fetch")) {
      reorgStop("the account " +
                QSettings("Hyades", "Hyades").value("reorg/account").toString() + " is not here");
      return;
    }
    if (!reorg_waiting_.isEmpty()) {
      bool failed = false;
      if (!reorgOver(failed)) return;
      const QString was = reorg_waiting_;
      reorg_waiting_.clear();
      if (failed) {
        if (was == "plan") {
          reorgStop("the map found no groups");
          return;
        }
        if (was == "create") {
          reorgStop("the mailbox " + reorg_making_ + " could not be made");
          return;
        }
        if (was == "check") {
          logf("reorganize: the check did not go through, again in a minute");
          reorg_retry_at_ = QDateTime::currentMSecsSinceEpoch() + 60000;
          return;
        }
      }
      if (was == "check" && state == "fetch") {
        // Only now is every mailbox the server has in the tree.
        const int here = reorgAccount();
        QStringList old;
        if (here >= 0)
          for (int b : reorgBoxes(here)) old << placeOf(b);
        QSettings("Hyades", "Hyades").setValue("reorg/old", old);
        logf("reorganize: %d mailboxes", int(old.size()));
        reorgSet("plan");
      } else if (was == "check" && state == "flush") {
        QSettings o("Hyades", "Hyades");
        const bool later = o.value("reorg/later").toBool();
        // Later goes last: stopped in between, a round too many is no harm.
        if (later) o.setValue("reorg/rest", true);
        reorgSet(later ? "plan" : "delete");  // the plan again: what is left
        o.setValue("reorg/later", false);
      } else if (was == "plan") {
        reorgNamed();
        reorgRound();
        // None to move: all of them are, and may wait here for the server.
        reorgSet(reorg_moves_.isEmpty() ? "flush" : "create");
      } else if (was == "create" && reorgBox(reorg_making_) < 0) {
        reorgStop("the mailbox " + reorg_making_ + " did not come from the server");
      }
      return;  // the next step at the next tick
    }
    if ((check_timer_ && check_timer_->isActive()) ||
        (filing_timer_ && filing_timer_->isActive()))
      return;

    QSettings o("Hyades", "Hyades");
    if (state == "fetch") {
      say("Reorganizing: fetching all of " + o.value("reorg/account").toString() +
          "'s mailboxes...");
      reorgCheck();
    } else if (state == "plan") {
      QByteArray config = "R\t" + QByteArray::number(o.value("reorg/count", 7).toInt()) +
                          '\t' + o.value("reorg/run").toString().toUtf8() + "\nA\n";
      const int in = inOf(account);
      if (in >= 0) config += "I\t" + QByteArray::number(in) + '\n';
      int boxes = 0;
      for (const QString &place : o.value("reorg/old").toStringList()) {
        const int b = folderAtPlace(place);
        if (b >= 0 && cb_.has_box(b)) {
          config += "F\t" + QByteArray::number(b) + '\n';
          ++boxes;
        }
      }
      if (boxes == 0) {
        reorgFinish();
        return;
      }
      reorg_names_.clear();
      reorg_moves_.clear();
      reorg_planning_ = true;
      reorg_waiting_ = "plan";
      say("Reorganizing: the map groups the messages...");
      startFiling(config, false);
    } else if (state == "create") {
      const QStringList names = o.value("reorg/names").toStringList();
      for (const QString &name : names) {
        if (reorgBox(name) >= 0) continue;
        logf("reorganize: makes %s", qPrintable(name));
        reorg_making_ = name;
        if (cb_.can_hold(account) == 2) {
          reorg_runs_ = check_runs_;
          reorg_waiting_ = "create";
          serverOp(account, "CREATE", name);
        } else {
          const QByteArray bytes = name.toUtf8();
          if (cb_.make_folder(account, bytes.constData(), bytes.size(), 1) <= 0) {
            reorgStop("the mailbox " + name + " could not be made");
            return;
          }
          rereadFolders();
        }
        return;  // one at a time
      }
      reorgSet("move");
    } else if (state == "move") {
      if (reorg_moves_.isEmpty()) {
        reorgSet("plan");  // stopped after the plan: it is asked again, the same
        return;
      }
      reorgMove();
    } else if (state == "flush") {
      say("Reorganizing: the moves go to the server...");
      reorgCheck();
    } else if (state == "delete") {
      QStringList tried = o.value("reorg/tried").toStringList();
      QStringList old = o.value("reorg/old").toStringList();
      // The deepest first: a mailbox inside another goes before it.
      std::sort(old.begin(), old.end(), [](const QString &a, const QString &b) {
        return a.count('/') > b.count('/');
      });
      for (const QString &place : old) {
        if (tried.contains(place)) continue;
        tried << place;
        o.setValue("reorg/tried", tried);
        const int b = folderAtPlace(place);
        if (b < 0) continue;
        long total = 0;
        const int left = cb_.open(b, &total);
        const QString name = folders[b].name;
        if (cb_.can_change(b) == 2) {
          logf("reorganize: deletes %s, %d messages left here", qPrintable(name), left);
          releaseFolder(b);
          reorg_runs_ = check_runs_;
          reorg_waiting_ = "delete";
          serverOp(b, "DELETE-EMPTY", "");
        } else if (cb_.can_change(b) == 1 && left == 0) {
          releaseFolder(b);
          cb_.change_folder(b, "", 0, -1);
          rereadFolders(true);
        } else {
          logf("reorganize: %s kept, %d messages in it", qPrintable(name), left);
        }
        return;  // one at a time
      }
      reorgFinish();
    }
  }

  // The names of the map's groups, made unlike every mailbox already under
  // the account: an old one of the same name would be taken for the new one,
  // and deleted with it.
  void reorgNamed() {
    const int account = reorgAccount();
    QSet<QString> taken;
    const int at = shown.indexOf(account);
    for (int k = at + 1; at >= 0 && k < shown.size() && folders[shown[k]].depth > 0; ++k)
      taken << folders[shown[k]].name.toLower();
    QSettings o("Hyades", "Hyades");
    QStringList names = o.value("reorg/names").toStringList();
    if (names.isEmpty()) {
      for (auto it = reorg_names_.cbegin(); it != reorg_names_.cend(); ++it) {
        QString name = it.value();
        for (int n = 2; taken.contains(name.toLower()); ++n)
          name = it.value() + QString(" %1").arg(n);
        taken << name.toLower();
        names << name;
      }
      QStringList groups;
      for (int k : reorg_names_.keys()) groups << QString::number(k);
      o.setValue("reorg/names", names);
      o.setValue("reorg/groups", groups);
    }
    // The group numbers, in the order the names are.
    const QStringList groups = o.value("reorg/groups").toStringList();
    reorg_targets_.clear();
    for (int i = 0; i < groups.size() && i < names.size(); ++i)
      reorg_targets_[groups[i].toInt()] = names[i];
    logf("reorganize: %s", qPrintable(names.join(", ")));
  }

  // Which of the moves planned are for now. The server numbers the messages
  // of a mailbox as they come, and a check keeps here the last of them, as
  // many as the account says: so the newest of each group go by themselves,
  // once the server has the others. Stopped between the two, the plan asked
  // again gives what is left, and reorg/later tells that the others still
  // wait to be flushed.
  void reorgRound() {
    QSettings o("Hyades", "Hyades");
    const int keep = accounts_[reorgRow()].last;
    if (keep <= 0 || o.value("reorg/rest").toBool()) return;
    QHash<int, int> left;
    for (const ReorgMove &m : reorg_moves_) ++left[m.group];
    QList<ReorgMove> older;  // the plan has the oldest first
    for (const ReorgMove &m : reorg_moves_)
      if (left[m.group]-- > keep) older << m;
    if (older.isEmpty() && !o.value("reorg/later").toBool()) return;
    o.setValue("reorg/later", true);
    reorg_moves_ = older;
  }

  // A few hundred moves a tick, so that the window stays alive.
  void reorgMove() {
    if (reorg_targets_.isEmpty()) reorgNamed();
    QFile journal(reorgJournal());
    journal.open(QIODevice::Append | QIODevice::Text);
    QSet<int> touched;
    long total = 0;
    int done = 0;
    while (!reorg_moves_.isEmpty() && done < 300) {
      const ReorgMove m = reorg_moves_.takeFirst();
      ++done;
      const int target = reorgBox(reorg_targets_.value(m.group));
      if (target < 0 || m.folder < 0 || m.folder >= folders.size()) continue;
      if (!touched.contains(m.folder)) cb_.open(m.folder, &total);
      if (!touched.contains(target)) cb_.open(target, &total);
      const int id = cb_.id_named(m.folder, m.file.constData(), m.file.size());
      if (id < 0) continue;
      const QString subject = header(m.folder, id, "subject");
      if (cb_.move(m.folder, id, target)) {
        ++reorg_moved_;
        touched << m.folder << target;
        journal.write((folders[m.folder].name + '\t' + folders[target].name + '\t' +
                       QString::fromUtf8(m.file) + '\t' + subject.simplified() + '\n')
                          .toUtf8());
      }
    }
    for (int f : touched) refresh(f);
    if (!reorg_moves_.isEmpty()) {
      say(QString("Reorganizing: %1 moved, %2 to go").arg(reorg_moved_).arg(reorg_moves_.size()));
      QTimer::singleShot(0, &window_, [this] {
        if (reorgState() == "move") reorgMove();
      });
      return;
    }
    logf("reorganize: %d messages moved, journal in %s", reorg_moved_,
         qPrintable(reorgJournal()));
    reorgSet("flush");
  }

  void reorgFinish() {
    QSettings o("Hyades", "Hyades");
    QStringList kept;
    for (const QString &place : o.value("reorg/old").toStringList()) {
      const int b = folderAtPlace(place);
      if (b >= 0) kept << folders[b].name;
    }
    const QStringList names = o.value("reorg/names").toStringList();
    o.remove("reorg");
    reorg_moves_.clear();
    reorg_targets_.clear();
    if (reorg_timer_) reorg_timer_->stop();
    logf("reorganize: done, %d moved into %s%s", reorg_moved_, qPrintable(names.join(", ")),
         kept.isEmpty() ? "" : qPrintable("; kept, not empty: " + kept.join(", ")));
    say(QString("Reorganized into %1 mailboxes").arg(names.size()) +
        (kept.isEmpty() ? QString() : "; kept, not empty: " + kept.join(", ")));
    reorg_moved_ = 0;
    fileMail({}, false);  // the map learns the new mailboxes
  }

  void startFiling(const QByteArray &config, bool asked) {
    if (filing_timer_ && filing_timer_->isActive()) {
      filing_queue_ += config;  // after the run going on: one at a time
      filing_queue_asked_ = filing_queue_asked_ || asked;
      return;
    }
    if (!filing_timer_) {
      filing_timer_ = new QTimer(&window_);
      QObject::connect(filing_timer_, &QTimer::timeout, &window_,
                       [this] { pollFiling(); });
    }
    filing_asked_ = asked;
    filing_moved_ = 0;
    filing_left_ = 0;
    gd_filing_start(config.constData(), config.size());
    filing_timer_->start(300);
  }

  void pollFiling() {
    QByteArray buffer(64 * 1024, 0);
    int running = 0;
    const int got = gd_filing_poll(buffer.data(), buffer.size(), &running);
    QSet<int> touched;
    long total = 0;
    for (const QByteArray &line : buffer.left(got).split('\n')) {
      if (line.isEmpty()) continue;
      const QList<QByteArray> cells = line.split('\t');
      if (line[0] == '=' && cells.size() > 3) {
        const int folder = cells[1].toInt(), id = cells[2].toInt(),
                  target = cells[3].toInt();
        if (target == folder || target < 0 || target >= folders.size() || folder < 0 ||
            folder >= folders.size()) {
          ++filing_left_;
          continue;
        }
        cb_.open(folder, &total);
        cb_.open(target, &total);  // so that the move has an Id to undo with
        const QString subject = header(folder, id, "subject");
        if (cb_.move(folder, id, target)) {
          ++filing_moved_;
          if (filter_report_)
            report_ << Report{subject, folders[folder].name, folders[target].name,
                              folder, target, cb_.last_id(target), false};
          touched << folder << target;
        }
      } else if (line[0] == 'N' && reorg_planning_ && cells.size() > 2) {
        reorg_names_[cells[1].toInt()] = QString::fromUtf8(cells[2]);
      } else if (line[0] == '>' && reorg_planning_ && cells.size() > 3) {
        reorg_moves_ << ReorgMove{cells[1].toInt(), cells[2], cells[3].toInt()};
      } else if (line[0] == '?') {
        ++filing_left_;
      } else if (line[0] == '+' && cells.size() > 1) {
        logf("filters: the map learnt %s messages", cells[1].constData());
      } else if (line[0] == '!') {
        logf("ERR filters: %s", line.constData() + 2);
      }
    }
    for (int f : touched) refresh(f);
    if (!touched.isEmpty()) refreshReport();
    if (running) return;
    filing_timer_->stop();
    if (reorg_planning_) {
      reorg_planning_ = false;
      logf("reorganize: %d groups, %d messages to move", int(reorg_names_.size()),
           int(reorg_moves_.size()));
    }
    if (filing_moved_ + filing_left_ > 0) {
      logf("filters: %d moved, %d left where they were", filing_moved_, filing_left_);
      if (filing_asked_ || filing_moved_ > 0)
        say(QString("Filtered by similarity: %1 of %2 moved")
                .arg(filing_moved_)
                .arg(filing_moved_ + filing_left_));
    }
    if (!filing_queue_.isEmpty()) {
      const QByteArray next = filing_queue_;
      const bool asked = filing_queue_asked_;
      filing_queue_.clear();
      filing_queue_asked_ = false;
      startFiling(next, asked);
    }
  }

  // Special > Filter Messages: the selected ones, where they are like.
  void filterSelected() {
    const QList<int> rows = selectedRows();
    const int folder = folderOf(view_);
    if (rows.isEmpty() || folder < 0) {
      say("Select messages in a mailbox first");
      return;
    }
    QList<QPair<int, int>> chosen;
    for (int row : rows) chosen << qMakePair(folder, view_->model->id(row));
    fileMail(chosen, true);
  }

  void refreshReport() {
    if (!report_table_) return;
    report_table_->setRowCount(report_.size());
    for (int i = 0; i < report_.size(); ++i) {
      const Report &r = report_[i];
      fill(report_table_, i, {r.subject, r.from, r.to, r.undone ? "undone" : ""});
    }
  }

  void undoReported() {
    const int row = report_table_ ? report_table_->currentRow() : -1;
    if (row < 0 || row >= report_.size() || report_[row].undone) return;
    Report &r = report_[row];
    if (!cb_.move(r.target, r.id, r.source)) {
      say("Cannot undo: see the log");
      return;
    }
    r.undone = true;
    logf("filters: undid the move of \"%s\"", qPrintable(r.subject));
    refresh(r.target);
    refresh(r.source);
    refreshReport();
    relearn();
  }

  QString accountPath() const { return dataPath("accounts.gpg"); }

  // Blocks of key=value lines, one block per personality, a blank line between.
  void parseAccount(const QByteArray &text) {
    accounts_.clear();
    books_.clear();
    Account current;
    bool any = false;
    const auto finish = [&] {
      if (!any) return;
      if (!current.book_url.isEmpty()) {
        books_ << current;
        current = Account{};
        any = false;
        return;
      }
      if (accounts_.isEmpty() && current.name.isEmpty())
        current.name = "<Dominant>";
      if (current.from.isEmpty()) current.from = fromLine();
      accounts_ << current;
      current = Account{};
      any = false;
    };
    for (const QByteArray &line : text.split('\n')) {
      if (line.isEmpty()) {
        finish();
        continue;
      }
      const int mark = line.indexOf('=');
      if (mark < 0) continue;
      const QByteArray key = line.left(mark), value = line.mid(mark + 1);
      any = true;
      if (key == "name") current.name = QString::fromUtf8(value);
      else if (key == "from") current.from = QString::fromUtf8(value);
      else if (key == "host") current.host = QString::fromUtf8(value);
      else if (key == "auth") current.authenticate = value != "0";
      else if (key == "imap") current.incoming = QString::fromUtf8(value);
      else if (key == "imapsec") current.incoming_security = value.toInt();
      else if (key == "check") current.check = value != "0";
      else if (key == "last") current.last = value.toInt();
      else if (key == "every") current.every = value.toInt();
      else if (key == "port") current.port = value.toInt();
      else if (key == "security") current.security = value.toInt();
      else if (key == "user") current.user = QString::fromUtf8(value);
      else if (key == "password") current.password = QString::fromUtf8(value);
      else if (key == "bookurl") current.book_url = QString::fromUtf8(value);
      else if (key == "smtpuser") current.smtp_user = QString::fromUtf8(value);
      else if (key == "smtppassword") current.smtp_password = QString::fromUtf8(value);
    }
    finish();
    account_ready_ = true;
    refreshPersonalities();
  }

  // gpg-agent may ask for the passphrase, so never on this thread.
  void unlock(std::function<void(bool)> done) {
    if (account_ready_) {
      done(true);
      return;
    }
    QFile file(accountPath());
    if (!file.open(QIODevice::ReadOnly)) {
      done(false);
      return;
    }
    if (unlocking_) {
      say("Still waiting for the passphrase");
      return;
    }
    unlocking_ = true;
    say("Waiting for the passphrase of the accounts file...");
    const QByteArray data = file.readAll();
    auto guard = alive_;
    std::thread([this, data, done, guard] {
      char *plain = nullptr;
      int size = 0;
      char status[512];
      const int length = gd_pgp_decrypt(data.constData(), data.size(), &plain,
                                        &size, status, sizeof status, nullptr);
      const QByteArray text = plain ? QByteArray(plain, size) : QByteArray();
      const bool ok = plain != nullptr;
      if (plain) gd_pgp_free(plain);
      const QByteArray why(status, length);
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (!guard->open) return;
      QMetaObject::invokeMethod(
          &window_,
          [this, text, ok, why, done] {
            unlocking_ = false;
            if (ok) {
              parseAccount(text);
            } else {
              logf("ERR accounts file: %s", why.constData());
              say("Cannot open the accounts file: " + QString::fromUtf8(why));
              if (why.startsWith("Not decrypted, no secret key") && setAsideAccounts(why)) {
                done(true);
                return;
              }
            }
            done(ok);
          },
          Qt::QueuedConnection);
    }).detach();
  }

  // An accounts file encrypted to a key whose secret part is not here can
  // never be read: rather than leaving Options and Personalities shut, it is
  // set aside, kept, if the user agrees, and the personalities start empty.
  bool setAsideAccounts(const QByteArray &why) {
    const int open = why.indexOf("(encrypted to ");
    const QString keys = open < 0 ? QString()
                                  : QString::fromUtf8(why.mid(open + 14)).section(')', 0, 0);
    const QString kept = accountPath() + ".unreadable-" +
                         QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
    const auto answer = QMessageBox::question(
        &window_, "Accounts File",
        QString("The accounts file cannot be decrypted: it was encrypted to %1, "
                "whose secret part is not in your keyring.\n\n"
                "Set it aside as %2 and enter the personalities again?")
            .arg(keys.isEmpty() ? QString("a key") : "the key " + keys, kept));
    if (answer != QMessageBox::Yes) return false;
    if (!QFile::rename(accountPath(), kept)) {
      logf("ERR accounts file: cannot rename it to %s", qPrintable(kept));
      say("Cannot set the accounts file aside");
      return false;
    }
    logf("accounts file set aside as %s: no secret key for %s", qPrintable(kept),
         qPrintable(keys));
    accounts_.clear();
    books_.clear();
    account_ready_ = true;
    refreshPersonalities();
    say("Accounts file set aside: enter the personalities in Tools > Personalities");
    return true;
  }

  bool saveAccount() {
    QByteArray text;
    for (const Account &a : accounts_)
      text += "name=" + a.name.toUtf8() + "\nfrom=" + a.from.toUtf8() +
              "\nhost=" + a.host.toUtf8() +
              "\nauth=" + (a.authenticate ? "1" : "0") +
              "\nimap=" + a.incoming.toUtf8() +
              "\nimapsec=" + QByteArray::number(a.incoming_security) +
              "\ncheck=" + (a.check ? "1" : "0") +
              "\nlast=" + QByteArray::number(a.last) +
              "\nevery=" + QByteArray::number(a.every) +
              "\nport=" + QByteArray::number(a.port) +
              "\nsecurity=" + QByteArray::number(a.security) +
              "\nuser=" + a.user.toUtf8() +
              "\nsmtpuser=" + a.smtp_user.toUtf8() +
              "\nsmtppassword=" + a.smtp_password.toUtf8() +
              "\npassword=" + a.password.toUtf8() + "\n\n";
    for (const Account &b : books_)
      text += "name=" + b.name.toUtf8() + "\nbookurl=" + b.book_url.toUtf8() +
              "\nuser=" + b.user.toUtf8() +
              "\npassword=" + b.password.toUtf8() + "\n\n";
    char *output = nullptr;
    int size = 0;
    char micalg[64], status[512];
    const QByteArray self = selfAddress().toUtf8();
    const int length =
        gd_pgp_protect(text.constData(), text.size(), 2 | 8, self.constData(), "",
                       &output, &size, micalg, sizeof micalg, status,
                       sizeof status);
    if (!output) {
      const QString why = QString::fromUtf8(status, length);
      logf("ERR accounts file: %s", qPrintable(why));
      say("Cannot encrypt the accounts file: " + why);
      return false;
    }
    writeFile(accountPath(), QString::fromUtf8(output, size));
    gd_pgp_free(output);
    QFile::setPermissions(accountPath(),
                          QFile::ReadOwner | QFile::WriteOwner);
    logf("accounts file written");
    return true;
  }

  void openAccount() {
    unlock([this](bool) {
      if (unlocking_) return;
      if (QFile::exists(accountPath()) && !account_ready_) return;
      account_ready_ = true;
      showPersonalities();
    });
  }

  // Special > Change Password: a personality's new password, in the
  // accounts file only; IMAP has no way to change it on the server, as the
  // POP password server of Eudora did. A separate SMTP password stays.
  void changePassword() {
    unlock([this](bool) {
      if (unlocking_) return;
      if (QFile::exists(accountPath()) && !account_ready_) return;
      account_ready_ = true;
      if (accounts_.isEmpty()) {
        say("There is no personality yet: Tools > Personalities");
        return;
      }
      QDialog dialog(&window_);
      dialog.setWindowTitle("Change Password");
      auto *form = new QFormLayout(&dialog);
      auto *who = new QComboBox;
      for (const Account &a : accounts_) who->addItem(a.name + "  (" + a.user + "@" + serverOf(a) + ")");
      form->addRow("Personality:", who);
      auto *first = new QLineEdit;
      auto *again = new QLineEdit;
      first->setEchoMode(QLineEdit::Password);
      again->setEchoMode(QLineEdit::Password);
      form->addRow("New password:", first);
      form->addRow("Again:", again);
      auto *note = new QLabel("The password changes here only, not on the server.");
      note->setWordWrap(true);
      form->addRow(note);
      auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
      form->addRow(buttons);
      QPushButton *ok = buttons->button(QDialogButtonBox::Ok);
      const auto judge = [first, again, ok] {
        ok->setEnabled(!first->text().isEmpty() && first->text() == again->text());
      };
      judge();
      QObject::connect(first, &QLineEdit::textChanged, &dialog, judge);
      QObject::connect(again, &QLineEdit::textChanged, &dialog, judge);
      QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
      QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
      if (dialog.exec() != QDialog::Accepted) return;
      const int row = who->currentIndex();
      if (row < 0 || row >= accounts_.size()) return;
      const QString before = accounts_[row].password;
      accounts_[row].password = first->text();
      if (!saveAccount()) {
        accounts_[row].password = before;
        return;
      }
      logf("personality %d: password changed", row);
      say("Password changed for " + accounts_[row].name);
    });
  }

  // As the Personalities window of Eudora 7's manual, pp. 113-115.
  void refreshPersonalities() {
    if (!people_list_) return;
    people_list_->clear();
    if (QFile::exists(accountPath()) && !account_ready_) {
      people_list_->addTopLevelItem(
          new QTreeWidgetItem(QStringList{"(double-click to unlock)"}));
      return;
    }
    if (accounts_.isEmpty())  // Eudora always lists the dominant personality
      people_list_->addTopLevelItem(new QTreeWidgetItem(
          QStringList{"<Dominant>", "(double-click to set up)"}));
    for (const Account &a : accounts_)
      people_list_->addTopLevelItem(new QTreeWidgetItem(
          QStringList{a.name, a.user + "@" + serverOf(a)}));
  }

  void showPersonalities() {
    wazoo_.show("personalities");
    refreshPersonalities();
  }

  QList<int> selectedPersonalities() const {
    QList<int> rows;
    for (QTreeWidgetItem *item : people_list_->selectedItems())
      rows << people_list_->indexOfTopLevelItem(item);
    std::sort(rows.begin(), rows.end());
    return rows;
  }

  void asPersonality(int row, const std::function<void()> &action) {
    if (row < 0 || row >= accounts_.size()) return;
    as_from_ = accounts_[row].from;
    action();
    as_from_.clear();
  }

  void newMessageAs(int row) {
    asPersonality(row, [this] { compose("", "", "", 0, -1, -1, -1, ""); });
  }

  void deletePersonalities() {
    QList<int> rows = selectedPersonalities();
    std::reverse(rows.begin(), rows.end());
    for (int row : rows) {
      if (row <= 0 || row >= accounts_.size()) continue;  // never <Dominant>
      if (QMessageBox::question(
              &window_, "Delete Personality",
              "Delete the personality " + accounts_[row].name + "?") !=
          QMessageBox::Yes)
        continue;
      logf("personality removed");
      accounts_.removeAt(row);
      saveAccount();
    }
    refreshPersonalities();
  }

  void personalityMenu(const QPoint &at) {
    if (QFile::exists(accountPath()) && !account_ready_) {
      openAccount();  // nothing on the rows can be done while they are locked
      return;
    }
    const QList<int> rows = selectedPersonalities();
    const bool one = rows.size() == 1;
    const int row = one ? rows[0] : -1;
    const bool usable = !rows.isEmpty() && !accounts_.isEmpty();
    QMenu menu;
    QAction *check = menu.addAction("Check Mail");
    check->setEnabled(usable);
    QAction *send = menu.addAction("Send Queued Messages");
    send->setEnabled(usable);
    QMenu *message = menu.addMenu("Message");
    message->setEnabled(one && usable);
    QAction *as_new = message->addAction("New Message As");
    QAction *as_reply = message->addAction("Reply As");
    QAction *as_all = message->addAction("Reply to All As");
    QAction *as_forward = message->addAction("Forward As");
    QAction *as_redirect = message->addAction("Redirect As");
    QAction *as_again = message->addAction("Send Again As");
    QAction *fresh = menu.addAction("New");
    QAction *properties = menu.addAction("Properties");
    properties->setEnabled(one);
    QAction *remove = menu.addAction("Delete");
    remove->setEnabled(usable && rows != QList<int>{0});
    QAction *chosen = menu.exec(people_list_->viewport()->mapToGlobal(at));
    if (!chosen) return;
    if (chosen == check) checkMail(rows);
    else if (chosen == send) sendQueued(rows);
    else if (chosen == as_new) newMessageAs(row);
    else if (chosen == as_reply) asPersonality(row, [this] { reply(false); });
    else if (chosen == as_all) asPersonality(row, [this] { reply(true); });
    else if (chosen == as_forward) asPersonality(row, [this] { forward(); });
    else if (chosen == as_redirect) asPersonality(row, [this] { redirect(); });
    else if (chosen == as_again) asPersonality(row, [this] { sendAgain(); });
    else if (chosen == properties) {
      account_ready_ = true;
      if (accounts_.isEmpty()) newAccountWizard();
      else editAccount(row);
    }
    else if (chosen == remove) deletePersonalities();
    else if (chosen == fresh) newAccountWizard();
  }

  void buildPersonalities() {
    people_list_ = new QTreeWidget;
    people_list_->setColumnCount(2);
    people_list_->setHeaderLabels({"Persona", "Account"});
    people_list_->setRootIsDecorated(false);
    people_list_->setUniformRowHeights(true);
    people_list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    people_list_->setContextMenuPolicy(Qt::CustomContextMenu);
    wazoo_.add("personalities", "Personalities", people_list_, left_group_, tabIcon("personalities"));
    QObject::connect(people_list_, &QTreeWidget::itemActivated, &window_,
                     [this](QTreeWidgetItem *item, int) {
      if (QFile::exists(accountPath()) && !account_ready_) openAccount();
      else if (accounts_.isEmpty()) {
        newAccountWizard();
      } else newMessageAs(people_list_->indexOfTopLevelItem(item));
    });
    QObject::connect(people_list_, &QTreeWidget::customContextMenuRequested,
                     &window_, [this](const QPoint &at) { personalityMenu(at); });
    auto *del = new QShortcut(Qt::Key_Delete, people_list_);
    del->setContext(Qt::WidgetShortcut);
    QObject::connect(del, &QShortcut::activated, &window_,
                     [this] { deletePersonalities(); });
    refreshPersonalities();
  }

  void editAccount(int row) {
    if (row >= accounts_.size()) return;
    if (row < 0) return;
    Account a = accounts_[row];
    const int bracket = a.from.indexOf('<');
    const QString known_real =
        bracket < 0 ? QString() : a.from.left(bracket).trimmed();
    QDialog dialog(&window_);
    dialog.setWindowTitle("Account Settings");
    auto *outer = new QVBoxLayout(&dialog);
    auto *tabs = new QTabWidget(&dialog);
    auto *generic = new QWidget;
    tabs->addTab(generic, "Generic Properties");
    outer->addWidget(tabs);
    auto *form = new QFormLayout(generic);
    auto *name = new QLineEdit(a.name, &dialog);
    auto *real = new QLineEdit(known_real, &dialog);
    auto *from = new QLineEdit(addressOf(a.from), &dialog);
    auto *user = new QLineEdit(a.user, &dialog);
    auto *password = new QLineEdit(a.password, &dialog);
    password->setEchoMode(QLineEdit::Password);
    form->addRow("Personality Name:", name);
    form->addRow("Real Name:", real);
    form->addRow("Email Address:", from);
    form->addRow("User Name:", user);
    form->addRow("Password:", password);
    auto *check_mail = new QCheckBox("Check Mail", &dialog);
    check_mail->setChecked(a.check);
    form->addRow("", check_mail);
    auto *incoming_page = new QWidget;
    tabs->addTab(incoming_page, "Incoming Mail");
    // Each personality sends through a server of its own, as Mailgun's.
    auto *outgoing_page = new QWidget;
    tabs->addTab(outgoing_page, "Outgoing Mail");
    auto *outgoing_form = new QFormLayout(outgoing_page);
    const SmtpRows smtp = smtpRows(outgoing_form, a);
    outgoing_form->addRow(new QLabel("With JMAP, mail goes out through the incoming server."));
    auto *incoming_form = new QFormLayout(incoming_page);
    auto *incoming = new QLineEdit(a.incoming, &dialog);
    auto *incoming_security = new QComboBox(&dialog);
    incoming_security->addItems({"STARTTLS (port 143)", "SSL/TLS (port 993)"});
    incoming_security->setCurrentIndex(a.incoming_security == 2 ? 1 : 0);
    QComboBox *protocol =
        protocolBox(a, incoming_security, incoming, smtpWidgets(smtp));
    incoming_form->addRow("Server:", incoming);
    incoming_form->addRow("Configuration:", protocol);
    incoming_form->addRow("Encryption:", incoming_security);
    auto *last = new QSpinBox(&dialog);
    last->setRange(0, 10000000);
    last->setSpecialValueText("All");  // shown for 0
    last->setSuffix(" per mailbox");
    last->setValue(a.last);
    incoming_form->addRow("Download only the last:", last);
    auto *every = new QSpinBox(&dialog);
    every->setRange(0, 1440);
    every->setSpecialValueText("Never");
    every->setSuffix(" minutes");
    every->setValue(a.every);
    incoming_form->addRow("Check mail every:", every);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    outer->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                     &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                     &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    a.name = name->text().trimmed();
    a.from = real->text().trimmed().isEmpty()
                 ? from->text().trimmed()
                 : real->text().trimmed() + " <" + from->text().trimmed() + ">";
    a.user = user->text().trimmed();
    a.password = password->text();
    readSmtp(smtp, a);
    a.check = check_mail->isChecked();
    a.last = last->value();
    a.every = every->value();
    a.incoming = incoming->text().trimmed();
    a.incoming_security = incomingSecurity(protocol, incoming_security);
    storeAccount(row, a);
  }

  struct SmtpRows {
    QLineEdit *host, *user, *password;
    QSpinBox *port;
    QCheckBox *authenticate;
    QComboBox *security;
  };

  SmtpRows smtpRows(QFormLayout *form, const Account &a) {
    SmtpRows r{new QLineEdit(a.host),
               new QLineEdit(a.smtp_user),
               new QLineEdit(a.smtp_password),
               new QSpinBox,
               new QCheckBox("Allow Authentication"),
               new QComboBox};
    r.port->setRange(1, 65535);
    r.port->setValue(a.port);
    r.user->setPlaceholderText("the same as the login name");
    r.password->setEchoMode(QLineEdit::Password);
    r.password->setPlaceholderText("the same as the login password");
    r.authenticate->setChecked(a.authenticate);
    // None: plain SMTP, only to a server on this machine (127.0.0.1, ::1,
    // localhost), such as a local relay; sending refuses any other host.
    r.security->addItems({"STARTTLS", "SSL/TLS", "None (this machine only)"});
    r.security->setCurrentIndex(a.security == 2 ? 1 : a.security == 0 ? 2 : 0);
    // A port the user chose stays; only the two usual ones follow the choice.
    QSpinBox *port = r.port;
    QObject::connect(r.security, QOverload<int>::of(&QComboBox::currentIndexChanged),
                     port, [port](int index) {
      if (port->value() == 587 || port->value() == 465)
        port->setValue(index == 1 ? 465 : 587);
    });
    form->addRow("SMTP Server:", r.host);
    form->addRow("Port:", r.port);
    form->addRow("Encryption:", r.security);
    form->addRow("", r.authenticate);
    form->addRow("SMTP User Name:", r.user);
    form->addRow("SMTP Password:", r.password);
    return r;
  }

  static std::vector<QWidget *> smtpWidgets(const SmtpRows &r) {
    return {r.host, r.port, r.security, r.authenticate, r.user, r.password};
  }

  static bool isJmap(const Account &a) { return a.incoming_security == 3; }

  // Where a personality's mail goes out, as the lists show it.
  static QString serverOf(const Account &a) {
    return isJmap(a) ? a.incoming : a.host;
  }

  // IMAP or JMAP. A JMAP account has no Encryption choice, its server
  // being a host or the https URL of its session, and sends through it, so
  // the SMTP rows are of no use to it.
  static QComboBox *protocolBox(const Account &a, QComboBox *security,
                                QLineEdit *server, std::vector<QWidget *> smtp) {
    auto *box = new QComboBox;
    box->addItems({"IMAP", "JMAP"});
    box->setCurrentIndex(isJmap(a) ? 1 : 0);
    const auto follow = [security, server, smtp](int index) {
      security->setEnabled(index == 0);
      server->setPlaceholderText(
          index == 1 ? "a host, or the https URL of its JMAP session" : QString());
      for (QWidget *w : smtp) w->setEnabled(index == 0);
    };
    follow(box->currentIndex());
    QObject::connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), box,
                     follow);
    return box;
  }

  static int incomingSecurity(QComboBox *protocol, QComboBox *security) {
    return protocol->currentIndex() == 1 ? 3 : security->currentIndex() == 1 ? 2 : 1;
  }

  static void readSmtp(const SmtpRows &r, Account &a) {
    a.host = r.host->text().trimmed();
    a.port = r.port->value();
    a.security = r.security->currentIndex() == 1 ? 2 : r.security->currentIndex() == 2 ? 0 : 1;
    a.authenticate = r.authenticate->isChecked();
    a.smtp_user = r.user->text().trimmed();
    a.smtp_password = r.password->text();
  }

  // Why this name and address cannot be used by personality row, or "".
  QString accountClash(int row, const QString &name,
                       const QString &address) const {
    if (name == "Local") return "Local is the name of the mail on this computer";
    for (int i = 0; i < accounts_.size(); ++i)
      if (i != row &&
          (accounts_[i].name == name ||
           addressOf(accounts_[i].from).compare(address, Qt::CaseInsensitive) == 0))
        return "Another personality has that name or address";
    return "";
  }

  // False, with the reason in not_stored_ and on the status bar, if not kept.
  bool storeAccount(int row, const Account &a) {
    not_stored_.clear();
    if (a.name.isEmpty() || addressOf(a.from).indexOf('@') < 0 ||
        (isJmap(a) ? a.incoming.isEmpty() : a.host.isEmpty())) {
      not_stored_ = isJmap(a) ? "a personality needs a name, a From address and a server"
                              : "a personality needs a name, a From address and an SMTP server";
      say(not_stored_);
      return false;
    }
    const QString clash = accountClash(row, a.name, addressOf(a.from));
    if (!clash.isEmpty()) {
      not_stored_ = clash;
      say(clash);
      return false;
    }
    if (row >= 0) accounts_[row] = a;
    else accounts_ << a;
    const bool saved = saveAccount();
    if (saved) say("Personality saved");
    else not_stored_ = "the accounts file was not written: see the log";
    refreshPersonalities();
    return saved;
  }

  // As the New Account Wizard of Eudora 7's manual, pp. 116-120, but for its
  // first page, which offers the import of another program's settings.
  void newAccountWizard() {
    account_ready_ = true;
    const bool dominant = accounts_.isEmpty();
    QWizard wizard(&window_);
    wizard.setWindowTitle("New Account Wizard");
    wizard.setWizardStyle(QWizard::ClassicStyle);
    const auto page = [&wizard](const QString &title, const QString &text) {
      auto *p = new CheckedPage;
      p->setTitle(title);
      p->setSubTitle(text);
      auto *form = new QFormLayout(p);
      form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
      wizard.addPage(p);
      return std::make_pair(p, form);
    };
    const auto warn = [&wizard](const QString &text) {
      QMessageBox::warning(&wizard, "New Account Wizard", text);
    };

    auto *name = new QLineEdit(dominant ? "<Dominant>" : "");
    if (!dominant) {
      auto [p, form] = page("Personality Name",
                            "The name that identifies this personality only, "
                            "for example \"Business\".");
      form->addRow("Personality Name:", name);
      p->registerField("name*", name);
      p->check = [&, this] {
        const QString clash = accountClash(-1, name->text().trimmed(), "");
        if (!clash.isEmpty()) warn(clash);
        return clash.isEmpty();
      };
    }

    const QString known = dominant ? fromLine() : QString();
    const int bracket = known.indexOf('<');
    auto *real = new QLineEdit(bracket < 0 ? QString() : known.left(bracket).trimmed());
    auto [p_real, f_real] = page("Personal Information",
                                 "Your name, as it appears on the mail you send.");
    f_real->addRow("Your Name:", real);

    auto *from = new QLineEdit(addressOf(known));
    auto [p_mail, f_mail] = page("E-mail Address", "Your full email address.");
    f_mail->addRow("E-mail Address:", from);
    p_mail->registerField("from*", from);
    p_mail->check = [&, this] {
      const QString address = from->text().trimmed();
      QString why = address.indexOf('@') < 1 ? "That is not an email address"
                                             : accountClash(-1, "", address);
      if (!why.isEmpty()) warn(why);
      return why.isEmpty();
    };

    auto *user = new QLineEdit;
    auto *password = new QLineEdit;
    password->setEchoMode(QLineEdit::Password);
    auto [p_login, f_login] = page(
        "Login Name", "The account name you use to reach your email, and its "
                      "password, kept in the encrypted accounts file.");
    f_login->addRow("Login Name:", user);
    f_login->addRow("Password:", password);
    p_login->registerField("user", user);  // JMAP may go with a token alone

    const QStringList sockets{"STARTTLS (port 143)", "SSL/TLS (port 993)"};
    auto *incoming = new QLineEdit;
    auto *in_security = new QComboBox;
    in_security->addItems(sockets);
    auto [p_in, f_in] = page("Incoming Email Server",
                             "The server your provider gives you for this account.");
    auto [p_out, f_out] = page("Outgoing Email Server",
                               "This is sometimes the same as your incoming server; "
                               "a JMAP account sends through its own.");
    const SmtpRows smtp = smtpRows(f_out, Account{});
    QComboBox *protocol =
        protocolBox(Account{}, in_security, incoming, smtpWidgets(smtp));
    f_in->addRow("Incoming Server:", incoming);
    f_in->addRow("Configuration:", protocol);
    f_in->addRow("Encryption:", in_security);
    // No incoming server: a personality that only sends, as through a
    // relay on this machine; Check Mail passes it by.
    incoming->setPlaceholderText("none: this personality only sends");
    p_in->check = [&, this] {
      if (protocol->currentIndex() == 1 && incoming->text().trimmed().isEmpty()) {
        warn("JMAP needs its server");
        return false;
      }
      const bool ok = protocol->currentIndex() == 1 || incoming->text().trimmed().isEmpty() ||
                      !user->text().trimmed().isEmpty();
      if (!ok) warn("An IMAP account needs its login name: go Back to it");
      return ok;
    };
    p_out->check = [&, this] {
      const bool ok = protocol->currentIndex() == 1 || !smtp.host->text().trimmed().isEmpty();
      if (!ok) warn("Where does your mail go out? Fill in the SMTP server");
      return ok;
    };

    auto [p_done, f_done] = page("Success", "Click Finish to create the personality.");
    f_done->addRow(new QLabel("It will be checking mail whenever you retrieve mail."));

    if (wizard.exec() != QDialog::Accepted) return;
    Account a;
    a.name = name->text().trimmed();
    const QString address = from->text().trimmed();
    a.from = real->text().trimmed().isEmpty()
                 ? address
                 : real->text().trimmed() + " <" + address + ">";
    a.user = user->text().trimmed();
    a.password = password->text();
    a.incoming = incoming->text().trimmed();
    a.incoming_security = incomingSecurity(protocol, in_security);
    readSmtp(smtp, a);
    storeAccount(-1, a);
  }

  // After the last '<': a name may hold one too, as "Bank <info@bank.it>".
  static QString addressOf(const QString &line) {
    const int open = line.lastIndexOf('<');
    return open < 0 ? line.trimmed()
                    : line.mid(open + 1).section('>', 0, 0).trimmed();
  }

  void changePersonality() {
    if (!composers_.contains(mdi_.activeSubWindow())) {
      say("Change Personality works on a composition window");
      return;
    }
    QMdiSubWindow *target = mdi_.activeSubWindow();
    unlock([this, target](bool) {
      if (unlocking_ || accounts_.isEmpty()) {
        if (!unlocking_) say("There are no personalities yet");
        return;
      }
      const auto sheet = composers_.constFind(target);
      if (sheet == composers_.constEnd()) return;
      QStringList names;
      for (const Account &a : accounts_) names << a.name;
      bool ok = false;
      const QString chosen = QInputDialog::getItem(
          &window_, "Change Personality", "Personality:", names, 0, false, &ok);
      if (!ok) return;
      const auto again = composers_.constFind(target);
      if (again == composers_.constEnd()) return;
      for (QTextBlock block = again->text->document()->begin();
           block.isValid() && !block.text().isEmpty(); block = block.next()) {
        if (!block.text().startsWith("From:")) continue;
        QTextCursor cursor(block);
        cursor.select(QTextCursor::LineUnderCursor);
        cursor.insertText("From: " + accounts_[names.indexOf(chosen)].from);
        break;
      }
    });
  }

  // Never asks for the passphrase by itself: only once the user has unlocked.
  void autoCheck() {
    if (!account_ready_ || (check_timer_ && check_timer_->isActive())) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<int> due;
    for (int i = 0; i < accounts_.size(); ++i) {
      const Account &a = accounts_[i];
      if (a.every <= 0 || !a.check || a.incoming.isEmpty()) continue;
      if (!last_check_.contains(i)) last_check_[i] = now;
      if (now - last_check_[i] >= a.every * 60000LL) {
        last_check_[i] = now;
        due << i;
      }
    }
    if (!due.isEmpty()) checkMail(due, true);
  }

  // Automatic: the timer's or a follow-up's, which never asks to go online.
  // Local mail: the system's mailbox for this user, /var/mail/<user> unless
  // Options say otherwise ("local/spool"), taken into Local's In.
  QString localSpool() const {
    const QString set = QSettings("Hyades", "Hyades").value("local/spool").toString();
    if (!set.isEmpty()) return set;
    const struct passwd *pw = getpwuid(getuid());
    return pw ? QString("/var/mail/") + QString::fromLocal8Bit(pw->pw_name) : QString();
  }

  // In a thread of its own: the spool's locks may make it wait up to twenty
  // seconds while the mail system delivers, and a big spool takes its time.
  void takeLocalMail() {
    const QString spool = localSpool();
    if (spool.isEmpty() || taking_spool_) return;
    taking_spool_ = true;
    const QByteArray path = QFile::encodeName(spool);
    auto guard = alive_;
    std::thread([this, path, guard] {
      const int got = gd_spool_take(path.constData(), path.size());
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (!guard->open) return;
      QMetaObject::invokeMethod(&window_, [this, path, got] { spoolTaken(path, got); },
                                Qt::QueuedConnection);
    }).detach();
  }

  void spoolTaken(const QByteArray &path, int got) {
    taking_spool_ = false;
    if (got <= 0) return;
    logf("local mail: %d new from %s", got, path.constData());
    rereadFolders(true);
    for (auto &entry : views_)
      if (cb_.absorb(entry.first) > 0) refresh(entry.first);
    markLater();
    say(QString("%1 new local messages in In").arg(got));
  }

  void checkMail(const QList<int> &only = {}, bool automatic = false) {
    takeLocalMail();  // no network, no personality needed
    if (!online("this mail check", !automatic)) return;
    if (check_timer_ && check_timer_->isActive()) {
      say("Already checking mail");
      return;
    }
    unlock([this, only](bool ok) {
      if (!ok || accounts_.isEmpty()) {
        if (!unlocking_) say("Set up a personality in Tools > Personalities first");
        return;
      }
      QByteArray config;
      for (int i = 0; i < accounts_.size(); ++i) {
        const Account &a = accounts_[i];
        if (a.incoming.isEmpty()) continue;
        if (only.isEmpty() ? !a.check : !only.contains(i)) continue;
        const int port = a.incoming_security == 2 ? 993 : 143;
        // The first personality's folder stays Dominant.sbd whatever it is
        // called, so that renaming it does not fetch the mail all over again.
        config += (i == 0 ? QByteArray("<Dominant>") : a.name.toUtf8()) + '\t' +
                  a.incoming.toUtf8() + '\t' +
                  QByteArray::number(port) + '\t' +
                  QByteArray::number(a.incoming_security) + '\t' +
                  QByteArray::number(reorgWhole(i) ? 0 : a.last) + '\t' +
                  a.user.toUtf8() + '\t' + a.password.toUtf8() + '\t' +
                  QByteArray::number(junkActive() ? junk_cutoff_ : 0) + '\n';
      }
      if (config.isEmpty()) {
        say("No personality has an incoming server to check");
        return;
      }
      if (!check_timer_) {
        check_timer_ = new QTimer(&window_);
        QObject::connect(check_timer_, &QTimer::timeout, &window_,
                         [this] { pollCheck(); });
      }
      check_new_ = 0;
      check_errors_ = 0;
      ++check_runs_;
      check_rows_.clear();
      for (int i = 0; i < accounts_.size(); ++i)
        if (!accounts_[i].incoming.isEmpty() && (only.isEmpty() ? accounts_[i].check : only.contains(i)))
          check_rows_ << i;
      logf("check mail");
      say("Checking mail...");
      cb_.imap_start(config.constData(), config.size());
      check_timer_->start(200);
      if (send_on_check_ && !(send_timer_ && send_timer_->isActive()) &&
          queuedCount() > 0)
        sendQueued();
    });
  }

  // Junk on arrival, once for each message: only the ones just fetched; the
  // rest is filed by similarity once the check is over (filing_new_). What
  // stays unread and out of Junk is announced as new mail.
  void deliverArrived() {
    const auto batch = arrived_;
    arrived_.clear();
    if (batch.isEmpty()) return;
    QSet<int> touched, absorbed;
    int fresh = 0, fresh_folder = -1, junked = 0;
    long total = 0;
    QString who, about;
    QSet<QString> known;  // the address books' addresses, read at the first need
    bool known_read = false;
    for (const auto &entry : batch) {
      const QString persona =
          entry.persona == "<Dominant>" ? QString("Dominant") : entry.persona;
      int folder = -1;
      for (int i : shown)
        if (folders[i].depth == 0 && folders[i].name == persona) folder = i;
      if (folder < 0) continue;
      // Once a batch: every file of the batch is on disk before its line
      // comes, and reading the mailbox again per message was N squared.
      if (!absorbed.contains(folder)) {
        cb_.open(folder, &total);
        cb_.absorb(folder);
        absorbed << folder;
      }
      touched << folder;  // absorbed here, so pollCheck's absorb finds nothing new
      const int id = cb_.id_named(folder, entry.file.constData(), entry.file.size());
      if (id < 0) continue;
      // Junk first, as in Eudora: what goes to the junk mailbox is not filtered.
      if (junkActive()) {
        const int junk = junkFolder(folder);
        const double score = spamicity(folder, id);
        if (junk >= 0 && score * 100 >= junk_cutoff_) {
          if (junk_book_ && !known_read) {
            known = knownAddresses();
            known_read = true;
          }
          if (!junk_book_ || !known.contains(senderAddress(folder, id))) {
            if (!absorbed.contains(junk)) {  // loaded, for the move to append to
              cb_.open(junk, &total);
              absorbed << junk;
            }
            if (cb_.move(folder, id, junk)) {
              ++junked;
              touched << folder << junk;
              continue;
            }
          }
        }
      }
      filing_new_ << qMakePair(folder, id);
      countStat("received");
      if (!entry.seen) {
        ++fresh;
        fresh_folder = folder;
        who = header(folder, id, "from");
        about = header(folder, id, "subject");
      }
    }
    for (int f : touched) refresh(f);
    if (junked > 0) logf("junk on arrival: %d of %d new to junk", junked, int(batch.size()));
    if (fresh > 0) {
      if (notify_) notifyNew(fresh, who, about);
      if (open_new_ && fresh_folder >= 0) openMailbox(fresh_folder);
      if (alert_ && window_.isActiveWindow()) {
        auto *box = new QMessageBox(QMessageBox::Information, "New Mail",
                                    fresh == 1 ? QString("You have new mail.")
                                               : QString("You have %1 new messages.")
                                                     .arg(fresh),
                                    QMessageBox::Ok, &window_);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
      }
    }
  }

  // A freedesktop notification, replacing the previous one. No action: a
  // click on it would start the program again through its desktop file.
  void notifyNew(int count, const QString &who, const QString &about) {
    QDBusMessage call = QDBusMessage::createMethodCall(
        "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications", "Notify");
    const QString summary =
        count == 1 ? QString("New mail") : QString("%1 new messages").arg(count);
    const QString body =
        count == 1 ? (who + "\n" + about).toHtmlEscaped() : QString();
    call << QString("Hyades") << notice_id_ << QString("hyades") << summary
         << body << QStringList() << QVariantMap() << qint32(-1);
    auto *watch = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(call), &window_);
    QObject::connect(watch, &QDBusPendingCallWatcher::finished, &window_,
                     [this, count](QDBusPendingCallWatcher *w) {
      const QDBusPendingReply<uint> reply = *w;
      if (reply.isError())
        logf("ERR notification: %s", qPrintable(reply.error().message()));
      else {
        notice_id_ = reply.value();
        logf("notification: %d new", count);
      }
      w->deleteLater();
    });
  }

  void pollCheck() {
    QByteArray buffer(64 * 1024, 0);
    int running = 0;
    const int got = cb_.imap_poll(buffer.data(), buffer.size(), &running);
    for (const QByteArray &line : buffer.left(got).split('\n')) {
      if (line.isEmpty()) continue;
      const QList<QByteArray> cells = line.split('\t');
      if (line[0] == '!') {
        ++check_errors_;
        logf("ERR imap: %s", line.constData() + 2);
        tasks_ << Task{0, "Check Mail", "", "Failed: " + QString::fromUtf8(line.mid(2))};
        refreshTasks();
        noteTaskError("Check Mail", "", QString::fromUtf8(line.mid(2)));
      } else if (line[0] == '-' && cells.size() > 2) {
        logf("imap: %s: %s is gone from the server, removed here",
             cells[1].constData(), cells[2].constData());
        server_op_ = true;  // the tree is read again in full
      } else if (line[0] == '~' && cells.size() > 3) {
        arrived_ << Arrival{QString::fromUtf8(cells[1]), cells[2], cells[3] == "1"};
      } else if (line[0] == '+' && cells.size() > 3) {
        const int count = cells[3].toInt();
        check_new_ += count;
        if (count > 0)
          logf("imap: %d new in %s", count, cells[2].constData());
      }
    }
    if (running) return;
    check_timer_->stop();
    rereadFolders(server_op_);
    server_op_ = false;
    deliverArrived();
    fileMail(filing_new_, false);  // and the maps learn what moved
    filing_new_.clear();
    for (auto &entry : views_)
      if (cb_.absorb(entry.first) > 0) {
        refresh(entry.first);
        if (fumlub_) selectFumlub(entry.second);
      }
    markLater();  // the server's flags may have changed any mailbox
    QString state = QString("%1 new messages").arg(check_new_);
    if (check_errors_ > 0) {
      state += QString(", %1 problems: see Task Errors").arg(check_errors_);
      if (task_front_) openTaskErrors();
    }
    say(state);
  }

  void buildTasks() {
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    tasks_table_ = table({"Subject", "To", "State"});
    tasks_table_->setColumnWidth(0, 260);
    tasks_table_->setColumnWidth(1, 180);
    outer->addWidget(tasks_table_);
    wazoo_.add("tasks", "Task Status", page, bottom_group_, tabIcon("tasks"));
    buildTaskErrors();
  }

  // Eudora's Task Errors, a tab beside Task Status: what went wrong in the
  // background, when, in which task; kept until deleted.
  void buildTaskErrors() {
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    errors_table_ = table({"Time", "Task", "About", "Error"});
    errors_table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    errors_table_->setColumnWidth(0, 140);
    errors_table_->setColumnWidth(1, 110);
    errors_table_->setColumnWidth(2, 180);
    errors_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(errors_table_, &QWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &at) {
      QMenu menu;
      QAction *copy = menu.addAction("Copy");
      QAction *remove = menu.addAction("Delete");
      QAction *clear = menu.addAction("Clear All");
      const bool any = !errors_table_->selectionModel()->selectedRows().isEmpty();
      copy->setEnabled(any);
      remove->setEnabled(any);
      clear->setEnabled(!task_errors_.isEmpty());
      QAction *chosen = menu.exec(errors_table_->viewport()->mapToGlobal(at));
      if (chosen == copy) copyTaskErrors();
      else if (chosen == remove) deleteTaskErrors();
      else if (chosen == clear) {
        task_errors_.clear();
        refreshTaskErrors();
      }
    });
    auto *del = new QShortcut(Qt::Key_Delete, errors_table_);
    del->setContext(Qt::WidgetShortcut);
    QObject::connect(del, &QShortcut::activated, &window_, [this] { deleteTaskErrors(); });
    outer->addWidget(errors_table_);
    wazoo_.add("errors", "Task Errors", page, bottom_group_, tabIcon("errors"));
  }

  // A task went wrong: a row of Task Errors, in front if Options say so.
  void noteTaskError(const QString &task, const QString &about, const QString &what) {
    task_errors_ << TaskError{QDateTime::currentDateTime(), task, about, what};
    while (task_errors_.size() > 500) task_errors_.removeFirst();
    refreshTaskErrors();
  }

  void refreshTaskErrors() {
    if (!errors_table_) return;
    errors_table_->setRowCount(task_errors_.size());
    for (int i = 0; i < task_errors_.size(); ++i) {
      const TaskError &e = task_errors_[i];
      fill(errors_table_, i,
           {QLocale().toString(e.when, QLocale::ShortFormat), e.task, e.about, e.what});
    }
  }

  void copyTaskErrors() {
    QStringList lines;
    for (const QModelIndex &index : errors_table_->selectionModel()->selectedRows()) {
      const TaskError &e = task_errors_.value(index.row());
      lines << e.when.toString(Qt::ISODate) + '\t' + e.task + '\t' + e.about + '\t' + e.what;
    }
    QGuiApplication::clipboard()->setText(lines.join('\n') + '\n');
  }

  void deleteTaskErrors() {
    QList<int> rows;
    for (const QModelIndex &index : errors_table_->selectionModel()->selectedRows())
      rows << index.row();
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows)
      if (row < task_errors_.size()) task_errors_.removeAt(row);
    refreshTaskErrors();
  }

  void openTaskErrors() {
    refreshTaskErrors();
    wazoo_.show("errors");
    errors_table_->setFocus();
  }

  void openTasks() {
    refreshTasks();
    const bool first = !wazoo_.shown("tasks") && !tasks_sized_;
    wazoo_.show("tasks");
    // Eudora's height for it, the first time, unless a saved layout says.
    if (first && wazoo_.mode("tasks") == wazoo::Mode::Docked &&
        !QSettings("Hyades", "Hyades").contains("wazoo/layout"))
      window_.resizeDocks({wazoo_.dock("tasks")}, {80}, Qt::Vertical);
    tasks_sized_ = true;
    tasks_table_->setFocus();
  }

  void refreshTasks() {
    if (!tasks_table_) return;
    tasks_table_->setRowCount(tasks_.size());
    for (int i = 0; i < tasks_.size(); ++i)
      fill(tasks_table_, i, {tasks_[i].subject, tasks_[i].to, tasks_[i].state});
  }

  // Ids: only these messages of Out, for Send Immediately.
  void sendQueued(const QList<int> &only = {}, const QSet<int> &ids = {}) {
    if (!online("sending the queued messages")) return;
    send_only_ = only;
    send_ids_ = ids;
    if (send_timer_ && send_timer_->isActive()) {
      say("Already sending");
      return;
    }
    unlock([this](bool ok) {
      if (!ok || accounts_.isEmpty()) {
        if (!unlocking_) say("Set up a personality in Tools > Personalities first");
        return;
      }
      startSending();
    });
  }

  void startSending() {
    const int out = folderNamed("Out");
    long total_k = 0;
    if (out < 0 || cb_.open(out, &total_k) < 0) {
      say("There is no Out mailbox");
      return;
    }
    QByteArray items(1 << 20, Qt::Uninitialized);
    const int used = cb_.claim(out, items.data(), items.size());
    if (used == 0) {
      say("Nothing is queued");
      return;
    }
    items.truncate(used);
    send_folder_ = out;
    tasks_.clear();
    batches_.clear();
    for (const QByteArray &line : items.split('\n')) {
      if (line.isEmpty()) continue;
      const int id = line.left(line.indexOf('\t')).toInt();
      if (!send_ids_.isEmpty() && !send_ids_.contains(id)) {
        cb_.send_done(out, id, 0);  // not asked for now: it stays queued
        continue;
      }
      const QString resent = header(out, id, "resent-from");
      const QString sender =
          addressOf(resent.isEmpty() ? header(out, id, "from") : resent);
      Task task{id, header(out, id, "subject"), header(out, id, "to"), "Sending"};
      int who = -1;
      for (int i = 0; i < accounts_.size(); ++i)
        if (addressOf(accounts_[i].from).compare(sender,
                                                 Qt::CaseInsensitive) == 0)
          who = i;
      if (who >= 0 && !send_only_.isEmpty() && !send_only_.contains(who)) {
        cb_.send_done(out, id, 0);  // another personality's: it stays queued
        continue;
      }
      if (who < 0) {
        cb_.send_done(out, id, 0);
        task.state = "Failed: no personality for " + sender;
        logf("ERR send: message %d: no personality for its From", id);
      } else {
        int at = 0;
        while (at < batches_.size() && batches_[at].who != who) ++at;
        if (at == batches_.size()) batches_ << Batch{who, {}};
        batches_[at].items += line + '\n';
      }
      tasks_ << task;
    }
    logf("send: %d messages, %d personalities", int(tasks_.size()),
         int(batches_.size()));
    refresh(out);
    openTasks();
    refreshTasks();
    if (batches_.isEmpty()) {
      say("Nothing could be sent: see Task Status");
      return;
    }
    if (!send_timer_) {
      send_timer_ = new QTimer(&window_);
      QObject::connect(send_timer_, &QTimer::timeout, &window_,
                       [this] { pollSending(); });
    }
    startBatch();
  }

  void startBatch() {
    const Batch batch = batches_.takeFirst();
    const Account &a = accounts_[batch.who];
    send_who_ = batch.who;
    // A JMAP account sends through its own server (Mail_Send, security 3).
    const QByteArray config = isJmap(a) ? a.incoming.toUtf8() + "\t0\t3\t" +
                                              a.user.toUtf8() + '\t' + a.password.toUtf8()
                                        : a.host.toUtf8() + '\t' +
                              QByteArray::number(a.port) + '\t' +
                              QByteArray::number(a.security) + '\t' +
                              (!a.authenticate ? QByteArray()
                               : a.smtp_user.isEmpty() ? a.user.toUtf8()
                                                       : a.smtp_user.toUtf8()) +
                              '\t' +
                              (a.smtp_password.isEmpty() ? a.password.toUtf8()
                                                         : a.smtp_password.toUtf8());
    logf("send: through %s", qPrintable(serverOf(a)));
    cb_.send_start(config.constData(), config.size(), batch.items.constData(),
                   batch.items.size());
    send_timer_->start(100);
  }

  void pollSending() {
    QByteArray buffer(64 * 1024, 0);
    int running = 0;
    const int got = cb_.send_poll(buffer.data(), buffer.size(), &running);
    for (const QByteArray &line : buffer.left(got).split('\n')) {
      if (line.isEmpty()) continue;
      const QList<QByteArray> cells = line.split('\t');
      if (line[0] == '!') {
        logf("ERR send: %s", line.constData() + 2);
        continue;
      }
      if (cells.size() < 2) continue;
      const int id = cells[1].toInt();
      const bool sent = line[0] == '+';
      const QString state =
          sent ? QString("Sent")
               : QString::fromUtf8(cells.size() > 2 ? cells[2] : QByteArray());
      // JMAP files the sent copy itself.
      if (sent && send_who_ >= 0 && !accounts_[send_who_].incoming.isEmpty() &&
          !isJmap(accounts_[send_who_])) {
        const QByteArray who = send_who_ == 0 ? QByteArray("Dominant")
                                              : accounts_[send_who_].name.toUtf8();
        if (cb_.queue_sent(send_folder_, id, who.constData(), who.size()))
          send_any_ = true;
        else
          noteTaskError("Send", header(send_folder_, id, "subject"),
                        "Sent, but its copy for the server's Sent mailbox could "
                        "not be kept: it is only in Out here");
      }
      cb_.send_done(send_folder_, id, sent ? 1 : 0);
      if (sent) countStat("sent");
      if (!sent) logf("ERR send: message %d: %s", id, qPrintable(state));
      // Options > Composing Mail, "Keep copies": off, the sent one goes to Trash.
      if (sent && !keep_copies_) {
        const int trash = folderNamed("Trash");
        if (trash >= 0 && cb_.move(send_folder_, id, trash)) refresh(trash);
      }
      for (Task &task : tasks_)
        if (task.id == id) {
          task.state = sent ? state : "Failed: " + state;
          if (!sent) noteTaskError("Send", task.subject + (task.to.isEmpty() ? "" : ", to " + task.to), state);
        }
    }
    refreshTasks();
    if (running) return;
    if (!batches_.isEmpty()) {
      startBatch();
      return;
    }
    send_timer_->stop();
    int sent = 0;
    for (Task &task : tasks_) {
      if (task.state == "Sent") ++sent;
      // The worker stopped or died before reaching it.
      if (task.state == "Sending") {
        cb_.send_done(send_folder_, task.id, 0);
        task.state = "Not sent: back in the queue";
      }
    }
    refreshTasks();
    refresh(send_folder_);
    say(QString("Sent %1 of %2").arg(sent).arg(tasks_.size()));
    for (auto &entry : views_)  // the copies Fcc put in other mailboxes
      if (entry.first != send_folder_ && cb_.absorb(entry.first) > 0)
        refresh(entry.first);
    if (send_any_) {
      send_any_ = false;
      checkMail({}, true);  // carries the copies to the server's Sent
    }
  }

  // The text of the active window: a message's, or a sheet's.
  QPlainTextEdit *activeText() {
    const auto message = messages_.constFind(mdi_.activeSubWindow());
    return message != messages_.constEnd() ? message->text : nullptr;
  }

  QTextEdit *activeSheet() {
    const auto sheet = composers_.constFind(mdi_.activeSubWindow());
    return sheet != composers_.constEnd() ? sheet->text : nullptr;
  }

  // From the cursor on, then from the top.
  template <class T>
  static bool findIn(T *text, const QString &wanted) {
    if (text->find(wanted)) return true;
    const QTextCursor before = text->textCursor();
    QTextCursor start = before;
    start.movePosition(QTextCursor::Start);
    text->setTextCursor(start);
    if (text->find(wanted)) return true;
    text->setTextCursor(before);
    return false;
  }

  void findText() {
    if (!activeText() && !activeSheet()) {
      openFind();
      return;
    }
    bool ok = false;
    const QString wanted =
        QInputDialog::getText(&window_, "Find Text", "Find:", QLineEdit::Normal,
                              last_find_, &ok);
    if (!ok || wanted.isEmpty()) return;
    last_find_ = wanted;
    findAgain();
  }

  void findAgain() {
    if (last_find_.isEmpty()) return;
    QPlainTextEdit *text = activeText();
    QTextEdit *sheet = activeSheet();
    if (!text && !sheet) return;
    if (text ? findIn(text, last_find_) : findIn(sheet, last_find_)) return;
    say("Not found: " + last_find_);
  }

  // A mailbox or folder and every one inside it, in the order of the tree.
  QList<int> withInside(int folder) const {
    QList<int> out{folder};
    const int at = shown.indexOf(folder);
    if (at < 0) return out;
    for (int k = at + 1; k < shown.size() && folders[shown[k]].depth > folders[folder].depth; ++k)
      out << shown[k];
    return out;
  }

  // The text chosen where the user is, in a line, a message or its preview.
  static QString chosenText() {
    QWidget *w = QApplication::focusWidget();
    if (auto *line = qobject_cast<QLineEdit *>(w)) return line->selectedText();
    if (auto *text = qobject_cast<QTextEdit *>(w)) return text->textCursor().selectedText();
    if (auto *plain = qobject_cast<QPlainTextEdit *>(w)) return plain->textCursor().selectedText();
    if (auto *view = dynamic_cast<HtmlView *>(w)) return view->selectedText();
    return {};
  }

  // Edit > Find > Search Web: the text chosen, in a web search, once the
  // user agrees to the address.
  void searchWeb() {
    QString words = chosenText().simplified();
    if (words.isEmpty()) {
      bool ok = false;
      words = QInputDialog::getText(&window_, "Search Web", "Words:", QLineEdit::Normal, {}, &ok)
                  .simplified();
      if (!ok || words.isEmpty()) return;
    }
    followLink("https://duckduckgo.com/?q=" +
               QString::fromLatin1(QUrl::toPercentEncoding(words.left(300))));
  }

  // Edit > Find > Search Mailbox / Mailfolder: Find Messages on the mailbox
  // in front, or on the folder that holds it and all inside, for the text
  // chosen if any.
  void searchHere(bool whole_folder) {
    const QString words = chosenText().simplified();
    int place = folderOf(view_);
    if (place < 0) {
      say("Open a mailbox first");
      return;
    }
    if (whole_folder) {
      const int at = shown.indexOf(place);
      for (int k = at - 1; k >= 0; --k)
        if (folders[shown[k]].depth < folders[place].depth) {
          place = shown[k];
          break;
        }
    }
    openFind();
    const int index = find_scope_->findData(place);
    if (index >= 0) find_scope_->setCurrentIndex(index);
    if (!words.isEmpty()) {
      find_needle1_->setText(words.left(200));
      startFind(false);
    }
  }

  // Find Messages' Save Search: the conditions and the place, by a name, for
  // Edit > Find > Find Messages Using.
  void saveSearch() {
    if (!find_table_) return;
    bool ok = false;
    const QString name =
        QInputDialog::getText(&window_, "Save Search", "Name:", QLineEdit::Normal, {}, &ok)
            .trimmed();
    if (!ok || name.isEmpty()) return;
    QSettings o("Hyades", "Hyades");
    const QString p = "find/saved/" + QString::fromLatin1(QUrl::toPercentEncoding(name)) + "/";
    const int place = find_scope_->currentData().toInt();
    o.setValue(p + "name", name);
    o.setValue(p + "field1", find_field1_->currentIndex());
    o.setValue(p + "match1", find_match1_->currentIndex());
    o.setValue(p + "needle1", find_needle1_->text());
    o.setValue(p + "join", find_join_->currentIndex());
    o.setValue(p + "field2", find_field2_->currentIndex());
    o.setValue(p + "match2", find_match2_->currentIndex());
    o.setValue(p + "needle2", find_needle2_->text());
    o.setValue(p + "place", place >= 0 ? folderPath(place) : QString());
    say("Search saved: " + name);
  }

  void fillSavedSearches(QMenu *menu) {
    menu->clear();
    QSettings o("Hyades", "Hyades");
    o.beginGroup("find/saved");
    const QStringList keys = o.childGroups();
    QList<QPair<QString, QString>> names;
    for (const QString &key : keys) names << qMakePair(o.value(key + "/name", key).toString(), key);
    o.endGroup();
    std::sort(names.begin(), names.end());
    if (names.isEmpty()) menu->addAction("(no saved search: Find Messages, Save Search)")->setEnabled(false);
    for (const auto &entry : names) {
      const QString key = entry.second;
      QObject::connect(menu->addAction(menuLabel(entry.first)), &QAction::triggered, &window_,
                       [this, key] { runSavedSearch(key); });
    }
    if (names.isEmpty()) return;
    menu->addSeparator();
    QMenu *remove = menu->addMenu("Delete Saved Search");
    for (const auto &entry : names) {
      const QString key = entry.second, name = entry.first;
      QObject::connect(remove->addAction(menuLabel(name)), &QAction::triggered, &window_,
                       [this, key, name] {
        QSettings("Hyades", "Hyades").remove("find/saved/" + key);
        say("Saved search deleted: " + name);
      });
    }
  }

  void runSavedSearch(const QString &key) {
    const QSettings o("Hyades", "Hyades");
    const QString p = "find/saved/" + key + "/";
    openFind();
    const auto pick = [](QComboBox *box, int index) {
      if (index >= 0 && index < box->count()) box->setCurrentIndex(index);
    };
    pick(find_field1_, o.value(p + "field1").toInt());
    pick(find_match1_, o.value(p + "match1").toInt());
    find_needle1_->setText(o.value(p + "needle1").toString());
    pick(find_join_, o.value(p + "join").toInt());
    pick(find_field2_, o.value(p + "field2").toInt());
    pick(find_match2_, o.value(p + "match2").toInt());
    find_needle2_->setText(o.value(p + "needle2").toString());
    const QString place = o.value(p + "place").toString();
    find_scope_->setCurrentIndex(0);
    for (int i : shown)
      if (!place.isEmpty() && folderPath(i) == place) {
        const int index = find_scope_->findData(i);
        if (index >= 0) find_scope_->setCurrentIndex(index);
      }
    startFind(false);
  }

  void startFind(bool rebuild) {
    if (!find_table_) return;
    const auto cleaned = [](const QLineEdit *line) {
      QString value = line->text();
      value.replace('\t', ' ');
      value.replace('\n', ' ');
      return value;
    };
    const QString needle1 = cleaned(find_needle1_);
    if (!rebuild && needle1.isEmpty()) {
      say("Find Messages: nothing to look for");
      return;
    }
    QStringList places;
    const int only = find_scope_->currentData().toInt();
    if (only >= 0 && !rebuild) {
      for (int i : withInside(only)) places << QString::number(i);
    } else {
      for (int i : shown) places << QString::number(i);
    }
    const QByteArray query =
        QStringList{places.join(','),
                    QString::number(find_field1_->currentIndex()),
                    QString::number(find_match1_->currentIndex()), needle1,
                    QString::number(find_join_->currentIndex()),
                    QString::number(find_field2_->currentIndex()),
                    QString::number(find_match2_->currentIndex()),
                    cleaned(find_needle2_), rebuild ? "1" : "0"}
            .join('\t')
            .toUtf8();
    find_table_->setRowCount(0);
    find_limited_ = false;
    find_rebuilding_ = rebuild;
    find_status_->setText(rebuild ? "Rebuilding the index..." : "Searching...");
    logf("find: %s", rebuild ? "rebuild index" : "search");
    find_clock_.start();
    cb_.find_start(query.constData(), query.size());
    find_timer_->start(40);
  }

  void pollFind() {
    QByteArray buffer(64 * 1024, 0);
    int running = 0;
    const int got = cb_.find_poll(buffer.data(), buffer.size(), &running);
    const QList<QByteArray> lines = buffer.left(got).split('\n');
    find_table_->setUpdatesEnabled(false);
    for (const QByteArray &line : lines) {
      if (line.isEmpty()) continue;
      if (line[0] == '=') {
        find_limited_ = true;
      } else if (line[0] == '!') {
        logf("ERR find: %s", line.constData() + 2);
      } else {
        const QList<QByteArray> cells = line.split('\t');
        if (cells.size() < 6) continue;
        const int folder = cells[1].toInt();
        const int row = find_table_->rowCount();
        find_table_->setRowCount(row + 1);
        fill(find_table_, row,
             {folder >= 0 && folder < folders.size() ? folders[folder].name : "",
              QString::fromUtf8(cells[3]), QString::fromUtf8(cells[4]),
              QString::fromUtf8(cells[5])});
        QTableWidgetItem *first = find_table_->item(row, 0);
        first->setData(Qt::UserRole, folder);
        first->setData(Qt::UserRole + 1, cells[2]);
      }
    }
    find_table_->setUpdatesEnabled(true);
    QString state = find_rebuilding_
                        ? QString("Index rebuilt")
                        : QString("%1 found").arg(find_table_->rowCount());
    if (find_limited_) state += " (the first ones only)";
    if (running) {
      find_status_->setText(state + "...");
      return;
    }
    find_timer_->stop();
    find_status_->setText(state);
    logf("find: %d results, %lld ms", int(find_table_->rowCount()),
         (long long)find_clock_.elapsed());
  }

  void openFound(int row) {
    const QTableWidgetItem *first = find_table_->item(row, 0);
    if (!first) return;
    const int folder = first->data(Qt::UserRole).toInt();
    const QByteArray name = first->data(Qt::UserRole + 1).toByteArray();
    openMailbox(folder);
    const auto view = views_.find(folder);
    if (view == views_.end()) return;
    const int id = cb_.id_named(folder, name.constData(), name.size());
    if (id < 0) {
      say("That message is no longer in " + folders[folder].name);
      return;
    }
    openMessage(view->second.model, cb_.row_of(folder, id));
  }

  void openFind() {
    if (find_sub_) {
      mdi_.setActiveSubWindow(find_sub_);
      find_needle1_->setFocus();
      return;
    }
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    const QStringList fields = {"Anywhere", "From", "To", "Cc", "Subject", "Body"};
    const QStringList matches = {"contains", "does not contain", "starts with",
                                 "ends with", "is"};
    const auto combo = [](const QStringList &items) {
      auto *box = new QComboBox;
      box->addItems(items);
      return box;
    };
    QHBoxLayout *first = commandBar(outer);
    find_field1_ = combo(fields);
    find_match1_ = combo(matches);
    find_needle1_ = new QLineEdit;
    first->addWidget(find_field1_);
    first->addWidget(find_match1_);
    first->addWidget(find_needle1_, 1);
    QHBoxLayout *second = commandBar(outer);
    find_join_ = combo({"(no second condition)", "and", "or"});
    find_field2_ = combo(fields);
    find_match2_ = combo(matches);
    find_needle2_ = new QLineEdit;
    second->addWidget(find_join_);
    second->addWidget(find_field2_);
    second->addWidget(find_match2_);
    second->addWidget(find_needle2_, 1);
    QHBoxLayout *bar = commandBar(outer);
    find_scope_ = new QComboBox;
    find_scope_->addItem("All mailboxes", -1);
    for (int i : shown) find_scope_->addItem(folders[i].name, i);
    bar->addWidget(find_scope_);
    QObject::connect(barButton(bar, "Search"), &QToolButton::clicked, &window_,
                     [this] { startFind(false); });
    QObject::connect(barButton(bar, "Stop"), &QToolButton::clicked, &window_,
                     [this] { cb_.find_cancel(); });
    QObject::connect(barButton(bar, "Rebuild Index"), &QToolButton::clicked,
                     &window_, [this] { startFind(true); });
    QObject::connect(barButton(bar, "Save Search..."), &QToolButton::clicked, &window_,
                     [this] { saveSearch(); });
    find_status_ = new QLabel;
    bar->addWidget(find_status_);
    bar->addStretch();
    find_table_ = table({"Mailbox", "From", "Date", "Subject"});
    find_table_->setColumnWidth(0, 120);
    find_table_->setColumnWidth(1, 180);
    find_table_->setColumnWidth(2, 140);
    find_table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    find_table_->verticalHeader()->setDefaultSectionSize(
        qMax(find_table_->fontMetrics().height() + 2, 17));
    outer->addWidget(find_table_);
    QObject::connect(find_table_, &QTableWidget::activated, &window_,
                     [this](const QModelIndex &index) { openFound(index.row()); });
    QObject::connect(find_needle1_, &QLineEdit::returnPressed, &window_,
                     [this] { startFind(false); });
    QObject::connect(find_needle2_, &QLineEdit::returnPressed, &window_,
                     [this] { startFind(false); });
    find_timer_ = new QTimer(page);
    QObject::connect(find_timer_, &QTimer::timeout, &window_,
                     [this] { pollFind(); });
    find_sub_ = child(page, "Find Messages", find_needle1_);
    find_sub_->resize(760, 460);
    QObject::connect(find_sub_, &QObject::destroyed, &window_, [this] {
      cb_.find_cancel();
      find_sub_ = nullptr;
      find_table_ = nullptr;
      find_timer_ = nullptr;
    });
  }

  void buildReport() {
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);
    QObject::connect(barButton(bar, "Undo"), &QToolButton::clicked, &window_,
                     [this] { undoReported(); });
    bar->addStretch();
    report_table_ = table({"Subject", "From", "To", "State"});
    report_table_->setColumnWidth(0, 340);
    outer->addWidget(report_table_);
    wazoo_.add("report", "Filter Report", page, mdi_group_, tabIcon("report"));
  }

  void openReport() {
    refreshReport();
    wazoo_.show("report");
    report_table_->setFocus();
  }


  // In: the first account's INBOX, its line in the tree, or else Local's In.
  void openIn() {
    for (int i = 0; i < folders.size(); ++i)
      if (folders[i].depth == 0 && folders[i].name == "Dominant") {
        openMailbox(i);
        return;
      }
    openNamed("In");
  }

  // The mailboxes open at exit, bottom to top, by their place in the tree,
  // for the next start.
  void keepOpen() {
    QStringList open;
    for (QMdiSubWindow *sub : mdi_.subWindowList(QMdiArea::StackingOrder))
      for (const auto &entry : views_)
        if (entry.second.sub == sub) open << folderPath(entry.first);
    QSettings("Hyades", "Hyades").setValue("box/open", open);
  }

  // At start, the mailboxes open at the last exit, each where it was, the
  // one on top last; a mailbox gone since is skipped.
  void reopen() {
    const QStringList open =
        QSettings("Hyades", "Hyades").value("box/open").toStringList();
    for (const QString &path : open)
      for (int i : shown)
        if (folderPath(i) == path) {
          openMailbox(i);
          break;
        }
  }

  void openNamed(const QString &name) {
    for (int i : shown)
      if (folders[i].name == name) {
        openMailbox(i);
        return;
      }
    notBuilt("Mailbox " + name);
  }

  // A link leaves this program only when the user says so, and shows where to.
  void followLink(const QString &url) {
    CleanLink clean = cleanLink(url);
    QUrl target(clean.url);
    QString scheme = target.scheme().toLower();
    if (scheme != "https" && scheme != "http" && scheme != "mailto") {
      clean = CleanLink{url, url, false};
      target = QUrl(url);
      scheme = target.scheme().toLower();
    }
    if (scheme != "https" && scheme != "http" && scheme != "mailto") {
      say("That link is not followed: " + url.left(120));
      return;
    }
    QString question = "Open this address?\n\n" + clean.url.left(500);
    if (clean.changed) question += "\n\nOriginal: " + clean.original.left(500);
    if (QMessageBox::question(&window_, "Open Link", question) ==
        QMessageBox::Yes) {
      QDesktopServices::openUrl(target);
      if (scheme != "mailto") noteLink(clean.url);
    }
  }

  // Eudora's Link History: the addresses opened from Hyades, newest
  // first, kept in link-history.tsv (time, address), at most 500.
  struct Link {
    QDateTime when;
    QString url;
  };

  QString linksPath() const { return dataPath("link-history.tsv"); }

  void loadLinks() {
    links_.clear();
    QFile file(linksPath());
    if (!file.open(QIODevice::ReadOnly)) return;
    for (const QByteArray &line : file.readAll().split('\n')) {
      const int tab = line.indexOf('\t');
      if (tab <= 0) continue;
      const QDateTime when = QDateTime::fromString(QString::fromUtf8(line.left(tab)), Qt::ISODate);
      const QString url = QString::fromUtf8(line.mid(tab + 1)).trimmed();
      if (when.isValid() && !url.isEmpty()) links_ << Link{when, url};
    }
  }

  void saveLinks() {
    QSaveFile file(linksPath());
    if (!file.open(QIODevice::WriteOnly)) return;
    for (const Link &l : links_)
      file.write((l.when.toString(Qt::ISODate) + '\t' + l.url + '\n').toUtf8());
    if (!file.commit()) logf("ERR cannot write %s", qPrintable(linksPath()));
  }

  void noteLink(const QString &url) {
    QString clean = url;
    clean.remove('\t');
    clean.remove('\n');
    clean.remove('\r');
    for (int i = 0; i < links_.size(); ++i)
      if (links_[i].url == clean) {
        links_.removeAt(i);
        break;
      }
    links_.prepend(Link{QDateTime::currentDateTime(), clean.left(2000)});
    while (links_.size() > 500) links_.removeLast();
    saveLinks();
    refreshLinks();
  }

  void buildLinkHistory() {
    loadLinks();
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    links_table_ = table({"Opened", "Address"});
    links_table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    links_table_->setColumnWidth(0, 140);
    links_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(links_table_, &QTableWidget::activated, &window_,
                     [this](const QModelIndex &index) {
      if (index.row() < links_.size()) followLink(links_[index.row()].url);
    });
    QObject::connect(links_table_, &QWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &at) {
      const QModelIndexList rows = links_table_->selectionModel()->selectedRows();
      QMenu menu;
      QAction *visit = menu.addAction("Visit");
      QAction *copy = menu.addAction("Copy Address");
      QAction *remove = menu.addAction("Delete");
      QAction *clear = menu.addAction("Clear All");
      visit->setEnabled(rows.size() == 1);
      copy->setEnabled(!rows.isEmpty());
      remove->setEnabled(!rows.isEmpty());
      clear->setEnabled(!links_.isEmpty());
      QAction *chosen = menu.exec(links_table_->viewport()->mapToGlobal(at));
      if (chosen == visit && rows.size() == 1 && rows.first().row() < links_.size()) {
        followLink(links_[rows.first().row()].url);
      } else if (chosen == copy) {
        QStringList urls;
        for (const QModelIndex &i : rows)
          if (i.row() < links_.size()) urls << links_[i.row()].url;
        QGuiApplication::clipboard()->setText(urls.join('\n'));
      } else if (chosen == remove) {
        deleteLinks();
      } else if (chosen == clear) {
        links_.clear();
        saveLinks();
        refreshLinks();
      }
    });
    auto *del = new QShortcut(Qt::Key_Delete, links_table_);
    del->setContext(Qt::WidgetShortcut);
    QObject::connect(del, &QShortcut::activated, &window_, [this] { deleteLinks(); });
    outer->addWidget(links_table_);
    refreshLinks();
    wazoo_.add("links", "Link History", page, mdi_group_, tabIcon("links"));
  }

  void refreshLinks() {
    if (!links_table_) return;
    links_table_->setRowCount(links_.size());
    for (int i = 0; i < links_.size(); ++i)
      fill(links_table_, i, {QLocale().toString(links_[i].when, QLocale::ShortFormat), links_[i].url});
  }

  void deleteLinks() {
    QList<int> rows;
    for (const QModelIndex &index : links_table_->selectionModel()->selectedRows()) rows << index.row();
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows)
      if (row < links_.size()) links_.removeAt(row);
    saveLinks();
    refreshLinks();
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
                     &QToolButton::clicked, &window_, [this] { reply(false); });
    QObject::connect(iconButton(bar, ToolReplyAll, "Reply to All"),
                     &QToolButton::clicked, &window_, [this] { reply(true); });
    QObject::connect(iconButton(bar, ToolForward, "Forward"),
                     &QToolButton::clicked, &window_, [this] { forward(); });
    QObject::connect(iconButton(bar, ToolRedirect, "Redirect"),
                     &QToolButton::clicked, &window_, [this] { redirect(); });
    bar->addStretch();

    auto *model = new MailModel(folder, rows, total_k, cb_);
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
    // The widths the user dragged last, in any mailbox; else ones that fit,
    // the date with a zone and the sort arrow.
    const int date_width =
        table->fontMetrics().horizontalAdvance(
            shownDate("29 Dec 2026 22:59:59 -0800")) +
        44;
    // Subject stretches to the edge: it has no width of its own.
    const int widths[Columns] = {22, 44, 22, 22, 56, 180,
                                 qMax(175, date_width), 52, 0, 40};
    {
      const QSettings o("Hyades", "Hyades");
      for (int column = 0; column < Columns; ++column)
        if (column != Subject)
          header->resizeSection(
              column,
              qMax(16, o.value(QString("box/width%1").arg(column), widths[column]).toInt()));
    }
    header->setSectionResizeMode(Subject, QHeaderView::Stretch);
    QObject::connect(header, &QHeaderView::sectionResized, header,
                     [header](int column, int, int size) {
                       // Only the user's drags, not hiding nor stretching.
                       if (column == Subject || size <= 0 || !header->isVisible() ||
                           !(QGuiApplication::mouseButtons() & Qt::LeftButton))
                         return;
                       QSettings("Hyades", "Hyades")
                           .setValue(QString("box/width%1").arg(column), size);
                     });
    header->setSortIndicator(Date, Qt::AscendingOrder);
    table->setSortingEnabled(true);
    table->setDragEnabled(true);
    table->setDragDropMode(QAbstractItemView::DragOnly);
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(table, &QWidget::customContextMenuRequested, &window_,
                     [this, table, folder](const QPoint &at) {
                       QMenu menu;
                       menu.addAction("Junk", [this] { junkSelected(true); });
                       menu.addAction("Not Junk", [this] { junkSelected(false); });
                       // The sender into an address book; in Out and Sent
                       // the sender is the owner, so not there.
                       const QString box = folders[folder].name;
                       if (box != "Out" && box != "Sent")
                         menu.addAction("Add to Addressbook...", [this] { makeBookEntry(); });
                       menu.addAction("Show Raw", [this] { showRaw(); });
                       menu.addSeparator();
                       menu.addAction("Delete", [this] { deleteSelected(); });
                       menu.exec(table->viewport()->mapToGlobal(at));
                     });
    table->viewport()->installEventFilter(
        new DragSelectGuard(table, [this] { return drag_select_; }));
    auto *preview = new ThemedText;
    preview->setReadOnly(true);
    preview->setFont(sheetFont());
    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(table);
    split->addWidget(preview);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    outer->addWidget(split);
    auto *read_timer = new QTimer(table);
    read_timer->setSingleShot(true);

    QObject::connect(table, &QTableView::activated, &window_,
                     [this, model](const QModelIndex &index) {
                       openMessage(model, index.row());
                     });

    QMdiSubWindow *sub = mdi_.addSubWindow(page);
    // addSubWindow makes it delete itself on close: forget it then, and the
    // next opening builds a new one.
    QObject::connect(sub, &QObject::destroyed, &window_, [this, folder] {
      if (close_with_box_) {
        QList<QMdiSubWindow *> open;
        for (auto m = messages_.cbegin(); m != messages_.cend(); ++m)
          if (m->folder == folder) open << m.key();
        for (QMdiSubWindow *w : open) w->close();
      }
      const auto gone = views_.find(folder);
      if (gone == views_.end()) return;
      if (view_ == &gone->second) view_ = nullptr;
      views_.erase(gone);
    });
    sub->setWindowTitle(folders[folder].name);
    sub->resize(820, 520);
    const QString memory =
        "box/window/" + QString::fromLatin1(QUrl::toPercentEncoding(folderPath(folder)));
    placeSub(sub, memory);
    View &view = views_[folder];
    view = View{sub, table, model, counter, preview, read_timer};
    QObject::connect(table->selectionModel(), &QItemSelectionModel::selectionChanged,
                     &window_, [this, folder] {
      const auto found = views_.find(folder);
      if (found == views_.end()) return;
      View &v = found->second;
      v.counter->setText(counterText(v));
      if (!preview_ || !v.preview) return;
      const QModelIndexList picked = v.table->selectionModel()->selectedRows();
      if (picked.size() != 1) {
        v.preview->clear();
        v.read_timer->stop();
        return;
      }
      const int row = picked.first().row();
      const QString text = v.model->body(row);
      v.preview->setPlainText(concentrate_ ? concentrated(text) : text);
      watchSignature(folder, v.model->id(row), text);
      v.read_timer->stop();
      if (preview_secs_ > 0 && unreadAt(v, row)) {
        const int id = v.model->id(row);
        QObject::disconnect(v.read_timer, nullptr, nullptr, nullptr);
        QObject::connect(v.read_timer, &QTimer::timeout, &window_, [this, folder, id] {
          const auto still = views_.find(folder);
          if (still == views_.end()) return;
          const int now = still->second.model->rowOf(id);
          if (now >= 0) still->second.model->setRead(now, true);
        });
        v.read_timer->start(preview_secs_ * 1000);
      }
    });
    applyMailbox(view);
    view_ = &view;
    if (QSettings("Hyades", "Hyades").value(memory + "/maximized").toBool())
      sub->showMaximized();
    else
      sub->show();
    new PlaceMemory(sub, memory, true);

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
    QFont chosen;
    if (!message_font_.isEmpty() && chosen.fromString(message_font_)) return chosen;
    return QFontDatabase::systemFont(QFontDatabase::FixedFont);
  }

  QMdiSubWindow *child(QWidget *page, const QString &title, QWidget *focus,
                       const QString &memory = QString()) {
    QMdiSubWindow *sub = mdi_.addSubWindow(page);
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->setWindowTitle(title);
    if (!memory.isEmpty()) {
      QSize size = windowSize();
      const QRect area = mdi_.viewport()->rect();
      if (area.isValid()) {
        size = size.boundedTo(area.size());
        sub->resize(size);
        sub->move(area.topLeft() + QPoint(qMax(0, (area.width() - size.width()) / 2),
                                          qMax(0, (area.height() - size.height()) / 2)));
      } else {
        sub->resize(size);
      }
      placeSub(sub, memory);
    } else {
      sub->resize(640, 420);
      // A cascade from the corner, rather than Qt's placing past the visible area.
      const int step = int(mdi_.subWindowList().size()) % 10;
      sub->move(24 + 24 * step, 24 + 24 * step);
    }
    sub->show();
    focus->setFocus();
    return sub;
  }

  void openMessage(MailModel *model, int row) {
    logf("activate message row %d", row);
    const QString state = model->text(row, Status);
    if (state == "D" || state == "Q") {
      const int draft = model->id(row);
      const QString kind =
          header(model->folder(), draft, "content-type").toLower();
      if (!kind.startsWith("multipart/encrypted") &&
          !kind.startsWith("multipart/signed")) {
        QByteArray buffer(1 << 24, Qt::Uninitialized);
        const int n = cb_.sheet(model->folder(), draft, buffer.data(),
                                buffer.size());
        compose("", "", "", 0, -1, -1, draft, QString::fromUtf8(buffer.constData(), n), "",
                3, htmlOf(model->folder(), draft));
        return;
      }
    }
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

    const QString content = model->body(row);
    const int id = model->id(row);
    const int folder = model->folder();
    if (content.startsWith("PGP: Unknown key")) addKeyButton(bar, folder, id);
    if (content.contains("\nAttachment: ")) attachmentButton(bar, folder, id);
    if (content.startsWith("PGP: Encrypted") || content.startsWith("PGP: Signed inside"))
      QObject::connect(barButton(bar, "Decrypt"), &QToolButton::clicked,
                       &window_, [this] { decryptCurrent(); });
    auto *text = new QPlainTextEdit(content);
    text->setReadOnly(true);
    text->setFont(sheetFont());
    readable(text);
    QByteArray html(1 << 24, Qt::Uninitialized);
    html.truncate(qMax(0, cb_.html(folder, id, html.data(), html.size())));
    HtmlView *html_view = nullptr;
    if (HtmlView::usable(html) && !content.startsWith("PGP:")) {
      HtmlView::Inline inline_image;
      if (html.contains("cid:")) {
        const QHash<QString, QByteArray> carried = inlineImages(folder, id);
        inline_image = [carried](const QString &cid) { return carried.value(cid); };
      }
      auto *view = new HtmlView(html, inline_image);
      html_view = view;
      view->link_clicked = [this](const QString &url) { followLink(url); };
      if (!view->remote().isEmpty() || !view->trackers().isEmpty())
        outer->addWidget(remoteBar(view, auto_images_));
      auto *area = new QScrollArea;
      area->setWidgetResizable(true);
      area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
      area->setWidget(view);
      auto *stack = new QStackedWidget;
      stack->addWidget(area);
      stack->addWidget(text);
      outer->addWidget(stack);
      QToolButton *as_text = barButton(bar, "Text");
      QObject::connect(as_text, &QToolButton::clicked, &window_, [stack, as_text] {
        const bool now_text = stack->currentIndex() == 0;
        stack->setCurrentIndex(now_text ? 1 : 0);
        as_text->setText(now_text ? "HTML" : "Text");
      });
    } else {
      outer->addWidget(text);
    }

    const QString memory = "message/window";
    QMdiSubWindow *sub = child(page, who + ", " + subject, text, memory);
    if (zoom_) sub->showMaximized();
    new PlaceMemory(sub, memory, true, false);
    messages_[sub] = OpenMessage{folder, id, text, bar, html_view};
    watchSignature(folder, id, content);
    QObject::connect(sub, &QObject::destroyed, &window_,
                     [this, sub] { messages_.remove(sub); });
    logf("open message \"%s\": %lld ms", qPrintable(subject),
         (long long)timer.elapsed());
  }

  // The message's own images by Content-ID: id NUL length NUL bytes, again.
  QHash<QString, QByteArray> inlineImages(int folder, int id) {
    QByteArray blob(1 << 24, Qt::Uninitialized);
    blob.truncate(qMax(0, cb_.images(folder, id, blob.data(), blob.size())));
    QHash<QString, QByteArray> found;
    qsizetype at = 0;
    while (at < blob.size()) {
      const qsizetype a = blob.indexOf('\0', at);
      const qsizetype b = a < 0 ? -1 : blob.indexOf('\0', a + 1);
      if (b < 0) break;
      bool ok = false;
      const qsizetype length = blob.mid(a + 1, b - a - 1).toLongLong(&ok);
      if (!ok || length < 0 || b + 1 + length > blob.size()) break;  // cut short
      found.insert(QString::fromUtf8(blob.mid(at, a - at)), blob.mid(b + 1, length));
      at = b + 1 + length;
    }
    return found;
  }

  // Remote images wait for the user: one message, this once, https only.
  // Ordinary images have their own button; tracking pixels need Load Trackers.
  // Automatic: Options > Display asks for the ordinary ones always, online only.
  QWidget *remoteBar(HtmlView *view, bool automatic) {
    auto *bar = new QWidget;
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(4, 2, 4, 2);
    const QStringList normal = view->remote();
    const QStringList track = view->trackers();
    const int total = int(normal.size() + track.size());
    auto *label = new QLabel(
        track.isEmpty()
            ? QString("Remote images blocked: %1").arg(total)
            : QString("Remote images blocked: %1 (%2 trackers)")
                  .arg(total).arg(track.size()));
    QPushButton *load = nullptr;
    QPushButton *load_trackers = nullptr;
    row->addWidget(label);
    row->addStretch();
    if (!normal.isEmpty()) {
      load = new QPushButton("Load");
      row->addWidget(load);
    }
    if (!track.isEmpty()) {
      load_trackers = new QPushButton("Load Trackers");
      row->addWidget(load_trackers);
    }
    const int blocked_trackers = int(track.size());
    auto run = [this, view, label, load, load_trackers, blocked_trackers](
                   const QStringList &urls, bool trackers) {
      if (!online(trackers ? "loading remote trackers" : "loading remote images"))
        return;
      if (load) load->setEnabled(false);
      if (load_trackers) load_trackers->setEnabled(false);
      label->setText(trackers
                         ? QString("Loading %1 trackers...").arg(urls.size())
                         : QString("Loading %1 remote images...").arg(urls.size()));
      logf(trackers ? "images: loading %d trackers" : "images: loading %d remote",
           int(urls.size()));
      const QPointer<HtmlView> to(view);
      const QPointer<QLabel> told(label);
      const QPointer<QPushButton> load_guard(load);
      const QPointer<QPushButton> trackers_guard(load_trackers);
      std::thread([urls, to, told, load_guard, trackers_guard, trackers,
                   blocked_trackers] {
        int loaded = 0, failed = 0;
        size_t total_bytes = 0;
        QString first_why;
        for (const QString &url : urls) {
          if (total_bytes > 25u * 1024 * 1024) {
            ++failed;
            continue;
          }
          char *data = nullptr;
          size_t length = 0;
          char why[256] = "";
          const QByteArray address = url.trimmed().toUtf8();
          QImage image;
          if (gd_fetch_https(address.constData(), 5 * 1024 * 1024, &data, &length,
                             why, sizeof why)) {
            total_bytes += length;
            image = QImage::fromData(QByteArray(data, qsizetype(length)));
            gd_fetch_free(data);
            if (image.isNull()) snprintf(why, sizeof why, "not an image");
          }
          if (image.isNull()) {
            ++failed;
            if (first_why.isEmpty()) first_why = QString::fromUtf8(why);
            continue;
          }
          ++loaded;
          QMetaObject::invokeMethod(qApp, [to, url, image] {
            if (to) to->addImage(url, image);
          }, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(qApp, [told, load_guard, trackers_guard,
                                         loaded, failed, first_why, trackers,
                                         blocked_trackers] {
          if (failed > 0)
            logf(trackers ? "ERR images: %d trackers loaded, %d not: %s"
                          : "ERR images: %d loaded, %d not: %s",
                 loaded, failed, qPrintable(first_why));
          else
            logf(trackers ? "images: %d trackers loaded" : "images: %d loaded",
                 loaded);
          if (load_guard) load_guard->setEnabled(true);
          if (trackers_guard) trackers_guard->setEnabled(true);
          if (!told) return;
          if (trackers) {
            told->setText(
                failed == 0
                    ? QString("Trackers loaded: %1").arg(loaded)
                    : QString("Trackers: %1 loaded, %2 not (%3)")
                          .arg(loaded).arg(failed).arg(first_why));
          } else {
            QString done =
                failed == 0
                    ? QString("Remote images loaded: %1").arg(loaded)
                    : QString("Remote images: %1 loaded, %2 not (%3)")
                          .arg(loaded).arg(failed).arg(first_why);
            if (blocked_trackers > 0)
              done += QString("; %1 trackers blocked").arg(blocked_trackers);
            told->setText(done);
          }
        }, Qt::QueuedConnection);
      }).detach();
    };
    if (load)
      QObject::connect(load, &QPushButton::clicked, &window_,
                       [run, normal] { run(normal, false); });
    if (load_trackers)
      QObject::connect(load_trackers, &QPushButton::clicked, &window_,
                       [run, track] { run(track, true); });
    if (automatic && !offline_ && load)
      QMetaObject::invokeMethod(load, "click", Qt::QueuedConnection);
    return bar;
  }

  QString header(int folder, int id, const char *name) {
    QByteArray buffer(65536, Qt::Uninitialized);
    const int n = cb_.header(folder, id, name, buffer.data(), buffer.size());
    return QString::fromUtf8(buffer.constData(), n);
  }

  // A window that has been decrypted knows more than the file does.
  QString messageText(int folder, int id) {
    const auto open = messages_.constFind(mdi_.activeSubWindow());
    if (open != messages_.constEnd())
      return open->text->toPlainText().section("\n\n", 1);
    QByteArray buffer(1 << 24, Qt::Uninitialized);
    const int n = cb_.plain(folder, id, buffer.data(), buffer.size());
    return QString::fromUtf8(buffer.constData(), n);
  }

  QString quoted(QString text) const {
    while (text.endsWith('\n')) text.chop(1);
    QString result;
    for (const QString &line : text.split('\n')) result += ">" + line + "\n";
    return result;
  }

  QString withPrefix(const QString &prefix, const QString &subject) const {
    return subject.startsWith(prefix, Qt::CaseInsensitive)
               ? subject
               : prefix + " " + subject;
  }

  QString fromLine() const {
    if (!as_from_.isEmpty()) return as_from_;
    if (account_ready_ && !accounts_.isEmpty()) return accounts_[0].from;
    return QSettings("Hyades", "Hyades").value("from").toString();
  }

  QString selfAddress() const { return addressOf(fromLine()); }

  // The priority of a message, 1 to 5, from its X-Priority.
  int priorityOf(int folder, int id) {
    const QString value = header(folder, id, "x-priority").trimmed();
    const int n = value.isEmpty() ? 3 : value.left(1).toInt();
    return n >= 1 && n <= 5 ? n : 3;
  }

  // Options > Replying, "Quote only the selected text".
  QString replyText(int folder, int id) {
    if (quote_selected_) {
      const auto open = messages_.constFind(mdi_.activeSubWindow());
      if (open != messages_.constEnd() && open->folder == folder && open->id == id) {
        const QString picked = chosenIn(*open);
        if (!picked.isEmpty()) return QString(picked).replace(QChar(0x2029), '\n');
      }
    }
    return messageText(folder, id);
  }

  struct ReplyParts {
    QString to, cc, content, excerpt;
  };

  // A styled original's HTML, for an excerpt; none when only the selected
  // text is quoted, or for one message answering several.
  QString excerptOf(int folder, int id) {
    if (quote_selected_) {
      const auto open = messages_.constFind(mdi_.activeSubWindow());
      if (open != messages_.constEnd() && open->folder == folder && open->id == id &&
          !chosenIn(*open).isEmpty())
        return {};
    }
    QByteArray html(1 << 24, Qt::Uninitialized);
    html.truncate(qMax(0, cb_.html(folder, id, html.data(), html.size())));
    return HtmlView::usable(html) ? QString::fromUtf8(html) : QString();
  }

  ReplyParts replyParts(int folder, int id, bool all, bool excerpt = true) {
    ReplyParts r;
    const QString reply_to = header(folder, id, "reply-to");
    r.to = reply_to.isEmpty() ? header(folder, id, "from") : reply_to;
    if (all) {
      QString others;
      for (const char *name : {"to", "cc"})
        for (const QString &item : header(folder, id, name).split(',')) {
          const QString one = item.trimmed();
          if (one.isEmpty()) continue;
          if (!include_self_ && one.contains(selfAddress(), Qt::CaseInsensitive))
            continue;
          others += (others.isEmpty() ? "" : ", ") + one;
        }
      if (to_into_cc_) r.cc = others;
      else if (!others.isEmpty()) r.to += ", " + others;
    }
    const QString intro =
        "At " + header(folder, id, "date") + ", " + header(folder, id, "from") + " wrote:\n";
    if (excerpt) r.excerpt = excerptOf(folder, id);
    r.content = r.excerpt.isEmpty() ? intro + "\n" + quoted(replyText(folder, id)) : intro;
    return r;
  }

  void reply(bool all, const QString &extra = "") {
    const bool reading = messages_.contains(mdi_.activeSubWindow());
    const QList<int> rows = reading ? QList<int>() : selectedRows();
    if (rows.size() > 1 && view_) {
      const int folder = view_->model->folder();
      QList<int> ids;
      for (int row : rows) ids << view_->model->id(row);
      if (multi_reply_) {
        for (int id : ids) replyOne(folder, id, all, extra);
        return;
      }
      // One message to every sender, quoting each.
      ReplyParts joined;
      for (int id : ids) {
        const ReplyParts r = replyParts(folder, id, all, false);
        joined.to += (joined.to.isEmpty() ? "" : ", ") + r.to;
        if (!r.cc.isEmpty()) joined.cc += (joined.cc.isEmpty() ? "" : ", ") + r.cc;
        joined.content += r.content + "\n";
      }
      compose(joined.to, withPrefix("Re:", header(folder, ids.first(), "subject")),
              joined.content + extra, 1, folder, ids.first(), -1, "", joined.cc,
              copy_priority_ ? priorityOf(folder, ids.first()) : 3);
      if (Composer *c = activeComposer()) c->to_all = all;
      return;
    }
    int folder = 0, id = 0;
    if (!currentMessage(&folder, &id)) return;
    replyOne(folder, id, all, extra);
  }

  void replyOne(int folder, int id, bool all, const QString &extra) {
    if (complete_replied_) remember("From: " + header(folder, id, "from") + "\n\n", true);
    const ReplyParts r = replyParts(folder, id, all);
    compose(r.to, withPrefix("Re:", header(folder, id, "subject")), r.content + extra,
            1, folder, id, -1, "", r.cc,
            copy_priority_ ? priorityOf(folder, id) : 3, "", r.excerpt);
    if (Composer *c = activeComposer()) c->to_all = all;
  }

  void forward(const QString &to = "") {
    int folder = 0, id = 0;
    if (!currentMessage(&folder, &id)) return;
    const QString intro = "Forwarded message from " + header(folder, id, "from") + ":\n";
    const QString excerpt = excerptOf(folder, id);
    compose(to, withPrefix("Fwd:", header(folder, id, "subject")),
            excerpt.isEmpty() ? intro + "\n" + quoted(messageText(folder, id)) : intro, 2,
            folder, id, -1, "", "", 3, "", excerpt);
  }

  void redirect(const QString &to = "") {
    int folder = 0, id = 0;
    if (!currentMessage(&folder, &id)) return;
    compose(to, header(folder, id, "subject"),
            "(The original message goes unchanged to the To line.)", 3, folder,
            id);
  }

  void sendAgain() {
    int folder = 0, id = 0;
    if (!currentMessage(&folder, &id)) return;
    QByteArray buffer(1 << 24, Qt::Uninitialized);
    const int n = cb_.sheet(folder, id, buffer.data(), buffer.size());
    compose("", "", "", 0, -1, -1, -1, QString::fromUtf8(buffer.constData(), n), "", 3,
            htmlOf(folder, id));
  }

  // A message's HTML part, if it is usable.
  QString htmlOf(int folder, int id) {
    QByteArray html(1 << 24, Qt::Uninitialized);
    html.truncate(qMax(0, cb_.html(folder, id, html.data(), html.size())));
    return HtmlView::usable(html) ? QString::fromUtf8(html) : QString();
  }

  QString dataPath(const QString &name) const {
    return QString::fromLocal8Bit(qgetenv("HOME")) +
           "/.local/share/Hyades/" + name;
  }

  QString fileText(const QString &path) const {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll())
                                          : QString();
  }

  void writeFile(const QString &path, const QString &text) {
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
      file.write(text.toUtf8());
      if (file.commit()) return;
    }
    logf("ERR cannot write %s", qPrintable(path));
    say("Cannot write " + path);
  }

  // The Alternate signature may have styles, kept beside it as HTML.
  QString signatureHtml(const QString &choice) const {
    if (choice.isEmpty() || choice.toLower() == "none" || choice.toLower() == "standard")
      return QString();
    return fileText(signaturePath(choice) + ".html");
  }

  // "-- " and the signature at the end of a body: with its styles if the
  // body has some, or if Options > Styled Text says so for a plain body
  // without attachments, as in Eudora.
  void appendSignature(QTextDocument *doc, const QString &choice, bool body_styled,
                       const QString &heads) {
    QString plain = signatureText(choice);
    if (plain.isEmpty()) return;
    const QString html = signatureHtml(choice);
    bool attached = false;
    for (const QString &line : heads.split('\n'))
      if (line.startsWith("Attached:", Qt::CaseInsensitive) && !line.mid(9).trimmed().isEmpty())
        attached = true;
    const bool with_styles = !html.isEmpty() && (body_styled || (sig_styles_ && !attached));
    QTextCursor c(doc);
    c.movePosition(QTextCursor::End);
    c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    c.insertText("-- ");
    c.insertBlock(QTextBlockFormat(), QTextCharFormat());
    if (with_styles) {
      styled::insertHtml(c, html, true);
    } else {
      while (plain.endsWith('\n')) plain.chop(1);
      c.insertText(plain);
    }
  }

  // Tools > Signature: Alternate and the named ones are written with
  // styles, as Eudora's text files and signatures may be; Standard stays
  // plain.
  void editSignature(const QString &name) {
    bool ok = false;
    const QString path = signaturePath(name);
    if (name.toLower() != "standard") {
      QDir().mkpath(dataPath("signatures"));
      QDialog dialog(&window_);
      dialog.setWindowTitle("Signature: " + (name.toLower() == "alternate" ? QString("Alternate") : name));
      dialog.resize(600, 360);
      auto *layout = new QVBoxLayout(&dialog);
      auto *edit = new styled::Edit(false);
      edit->setFont(sheetFont());
      edit->document()->setDefaultFont(sheetFont());
      const QString html = fileText(path + ".html");
      if (!html.isEmpty()) {
        QTextCursor c(edit->document());
        styled::insertHtml(c, html, true);
      } else {
        edit->setPlainText(fileText(path));
      }
      edit->document()->clearUndoRedoStacks();
      layout->addWidget(styled::formatBar(edit, &dialog));
      layout->addWidget(edit);
      auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
      QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
      QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
      layout->addWidget(buttons);
      if (dialog.exec() != QDialog::Accepted) return;
      writeFile(path, styled::plainBody(edit->document(), false));
      if (styled::isStyled(edit->document(), false, sheetFont()))
        writeFile(path + ".html", styled::htmlBody(edit->document(), false, sheetFont()));
      else
        QFile::remove(path + ".html");
      return;
    }
    const QString text = QInputDialog::getMultiLineText(
        &window_, "Signature", name, fileText(path), &ok);
    if (ok) writeFile(path, text);
  }

  struct Composer {
    int kind;
    int origin_folder;
    int origin_id;
    int draft;
    styled::Edit *text;
    QToolButton *encrypt;
    QToolButton *sign;
    QComboBox *signature;
    QComboBox *priority;
    QComboBox *encoding;
    QString stationery = {};  // opened from the Stationery window, to be saved back
    bool to_all = false;      // a Reply to All, for BossWatch
  };

  Composer *activeComposer() {
    const auto found = composers_.find(mdi_.activeSubWindow());
    return found == composers_.end() ? nullptr : &found.value();
  }

  // Signing asks gpg-agent for the passphrase, and the pinentry may stay up
  // as long as the user leaves it: a dummy signature is made first, in a
  // thread of its own, with the window usable. With the passphrase in the
  // agent, the message is then queued as asked, and signed at once.
  void unlockSigner(QMdiSubWindow *sub, bool now) {
    if (unlocking_signer_) {
      say("Still waiting for the passphrase of the signing key");
      return;
    }
    Composer *c = &composers_[sub];
    QString from;
    for (const QString &line : c->text->toPlainText().split('\n')) {
      if (line.trimmed().isEmpty()) break;
      if (line.startsWith("From:", Qt::CaseInsensitive)) from = line.mid(5).trimmed();
    }
    static const QRegularExpression angle("<([^>]+)>");
    const QRegularExpressionMatch m = angle.match(from);
    const QByteArray signer =
        (!signer_.isEmpty() ? signer_ : m.hasMatch() ? m.captured(1) : from).toUtf8();
    const int mode = smime_ ? 1 + 4 : 1;
    unlocking_signer_ = true;
    say("Signing: gpg-agent may ask for the passphrase");
    auto guard = alive_;
    QPointer<QMdiSubWindow> to(sub);
    std::thread([this, guard, signer, mode, to, now] {
      char *output = nullptr;
      int size = 0;
      char micalg[64], status[1024];
      const int n = gd_pgp_protect("unlock", 6, mode, "", signer.constData(), &output,
                                   &size, micalg, sizeof micalg, status, sizeof status);
      const bool ok = output != nullptr;
      if (output) gd_pgp_free(output);
      const QString why = ok ? QString() : QString::fromUtf8(status, qMax(0, n));
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (!guard->open) return;
      QMetaObject::invokeMethod(&window_, [this, to, now, ok, why] {
        unlocking_signer_ = false;
        if (!ok) {
          logf("sign: the key is not usable: %s", qPrintable(why));
          QMessageBox::warning(&window_, "Not queued",
                               why.isEmpty() ? "The signing key is not usable" : why);
          return;
        }
        if (!to || !composers_.contains(to)) return;  // closed meanwhile
        unlocked_ << to.data();
        mdi_.setActiveSubWindow(to);
        submit(true, now);
      }, Qt::QueuedConnection);
    }).detach();
  }

  // Now: queue it, then send it alone (Send Immediately).
  void submit(bool queue, bool now = false) {
    QMdiSubWindow *sub = mdi_.activeSubWindow();
    Composer *c = activeComposer();
    if (!c) {
      say("No message being written");
      return;
    }
    if (queue && c->sign->isChecked() && !unlocked_.remove(sub)) {
      unlockSigner(sub, now);
      return;
    }
    const int out = folderNamed("Out");
    if (out < 0) {
      logf("ERR compose: there is no Out mailbox");
      say("There is no Out mailbox");
      return;
    }
    // The sheet's lines as Mail_Compose reads them, the body in plain text,
    // and its HTML if it has styles (Options > Styled Text).
    std::unique_ptr<QTextDocument> doc(c->text->document()->clone());
    const QFont base = c->text->document()->defaultFont();
    QString heads;
    for (QTextBlock b = doc->begin(); b.isValid() && !b.text().trimmed().isEmpty(); b = b.next())
      heads += b.text() + '\n';
    const QString unsigned_body = styled::plainBody(doc.get(), true);
    if (queue && c->kind != 3) {
      const QString signature = signatureText(c->signature->currentText());
      // Already on the sheet (Show signature while composing), wherever the
      // user went on writing: not twice.
      if (!signature.isEmpty() && !unsigned_body.trimmed().endsWith(signature.trimmed()) &&
          !unsigned_body.contains("\n-- \n" + signature.trimmed()))
        appendSignature(doc.get(), c->signature->currentText(),
                        styled::isStyled(doc.get(), true, base), heads);
    }
    QString text = heads + "\n" + styled::plainBody(doc.get(), true);
    QString html;
    bool html_only = false;
    if (c->kind != 3 && styled::isStyled(doc.get(), true, base)) {
      int mode = styled_send_;
      if (queue && styled_ask_) {
        QMessageBox ask(QMessageBox::Question, "Styled Text",
                        "This message has text styles. Send it how?", QMessageBox::Cancel,
                        &window_);
        QPushButton *both = ask.addButton("Plain and Styled", QMessageBox::AcceptRole);
        QPushButton *only = ask.addButton("Styled Only", QMessageBox::AcceptRole);
        QPushButton *plain = ask.addButton("Plain Only", QMessageBox::AcceptRole);
        ask.setDefaultButton(both);
        ask.exec();
        if (ask.clickedButton() == both) mode = 0;
        else if (ask.clickedButton() == only) mode = 1;
        else if (ask.clickedButton() == plain) mode = 2;
        else return;
      }
      // A draft keeps its styles, whatever goes out at the end.
      if (!queue || mode != 2) html = styled::htmlBody(doc.get(), true, base);
      html_only = queue && mode == 1;
    }
    // Nicknames become addresses in what leaves; the window keeps them.
    if (queue) {
      QString unknown;
      if (!expandSheet(&text, &unknown)) {
        QMessageBox::warning(&window_, "Not queued",
                             "\"" + unknown + "\" is not an address, nor a nickname "
                             "in the Address Book.");
        return;
      }
    }
    if (queue && warn_subject_) {
      bool none = false;
      for (const QString &line : text.split('\n')) {
        if (line.trimmed().isEmpty()) break;
        if (line.startsWith("Subject:", Qt::CaseInsensitive))
          none = line.mid(8).trimmed().isEmpty();
      }
      if (none && QMessageBox::question(&window_, "No Subject",
                                        "Queue this message with no subject?") !=
                      QMessageBox::Yes)
        return;
    }
    if (queue && c->kind != 3) {
      const QStringList why = bossWatch(text, c->to_all);
      if (!why.isEmpty() &&
          QMessageBox::question(&window_, "BossWatch",
                                "This message " + why.join(";\n") + ".\n\nQueue it anyway?") !=
              QMessageBox::Yes)
        return;
    }
    if (queue && c->kind != 3 && mood_warn_ > 0) {
      QStringList found;
      const int mood = moodOf(unsigned_body, &found);
      static const char *const names[] = {"calm", "a little heated", "heated", "a flame"};
      if (mood >= mood_warn_ &&
          QMessageBox::question(
              &window_, "MoodWatch",
              QString("MoodWatch reads this message as %1 (%2 of 3): %3.\n\nQueue it anyway?")
                  .arg(names[mood])
                  .arg(mood)
                  .arg(found.mid(0, 8).join(", "))) != QMessageBox::Yes)
        return;
    }
    if (queue) countStat(c->kind == 1 ? "replies" : c->kind == 2 ? "forwards"
                         : c->kind == 3 ? "redirects" : "new");
    if (queue && spelling.warn && c->kind != 3) {
      int wrong = 0;
      for (const QString &line : unsigned_body.split('\n'))
        wrong += int(misspelled(line).size());
      if (wrong > 0 &&
          QMessageBox::question(&window_, "Spelling",
                                QString("%1 words may be misspelled. Queue it anyway?")
                                    .arg(wrong)) != QMessageBox::Yes)
        return;
    }
    if (queue && wrap_ && c->kind != 3) text = wrapped(text);
    // Private to Mail_Compose, never sent: the priority, quoted-printable,
    // and whether a reply wants its copy in the original's mailbox.
    const bool fcc = fcc_ && c->kind == 1 && c->origin_folder >= 0 &&
                     !(folders[c->origin_folder].name == "In" &&
                       folders[c->origin_folder].depth > 0) &&
                     folders[c->origin_folder].depth > 0;
    const QByteArray sheet =
        (QString("X-GrumpyDove-Options: priority=%1; qp=%2; fcc=%3; enc=%4; "
                 "textbody=%5; smime=%6; self=%7%8%9\n")
             .arg(c->priority->currentIndex() + 1)
             .arg(use_qp_ ? 1 : 0)
             .arg(fcc ? 1 : 0)
             .arg(c->encoding->currentIndex() == 1 ? "uu" : "mime")
             .arg(text_in_body_ ? 1 : 0)
             .arg(smime_ ? 1 : 0)
             .arg(encrypt_self_ ? 1 : 0)
             .arg(signer_.isEmpty() ? QString() : "; signer=" + signer_)
             .arg(html_only ? "; html=only" : "") +
         text)
            .toUtf8();
    const QByteArray styled_body = html.toUtf8();
    char status[2048];
    const int result = cb_.compose(
        out, sheet.constData(), sheet.size(), styled_body.constData(), styled_body.size(),
        queue ? 1 : 0,
        c->encrypt->isChecked() ? 1 : 0, c->sign->isChecked() ? 1 : 0, c->kind,
        c->origin_folder, c->origin_id, c->draft, status, sizeof status);
    if (result <= 0) {
      const QString why = QString::fromUtf8(status, -result);
      logf("compose not done: %s", qPrintable(why));
      QMessageBox::warning(&window_, queue ? "Not queued" : "Not saved",
                           why.isEmpty() ? "See the log" : why);
      return;
    }
    if (c->kind == 1 || c->kind == 2) refresh(c->origin_folder);
    refresh(out);
    logf("%s message %d in Out (encrypt %d, sign %d)",
         queue ? "queued" : "saved", result, int(c->encrypt->isChecked()),
         int(c->sign->isChecked()));
    if (queue) {
      remember(text);
      say("Queued in Out");
      sub->close();
      if (now) sendNow(result);
    } else {
      c->draft = result;
      say("Saved in Out");
    }
  }

  void sendNow(int id) {
    if (!online("", false)) {
      say("Working offline: queued in Out");
      return;
    }
    if (send_timer_ && send_timer_->isActive()) {
      say("Queued in Out: another sending is under way");
      return;
    }
    logf("send immediately: message %d", id);
    sendQueued({}, {id});
  }

  // ------- Options > Auto-Completion: a history of addresses, and the books

  QString historyPath() const { return dataPath("history"); }

  QHash<QString, int> loadHistory() const {
    QHash<QString, int> uses;
    for (const QString &line : fileText(historyPath()).split('\n')) {
      const int tab = line.indexOf('\t');
      if (tab > 0) uses[line.mid(tab + 1)] = line.left(tab).toInt();
    }
    return uses;
  }

  // The addresses of a sheet's To, Cc and Bcc lines go in the history, and
  // its From line's when it is the original of a reply.
  void remember(const QString &sheet, bool from = false) {
    QHash<QString, int> uses = loadHistory();
    for (const QString &line : sheet.section("\n\n", 0, 0).split('\n')) {
      const QString name = line.section(':', 0, 0).trimmed().toLower();
      if (name != "to" && name != "cc" && name != "bcc" && !(from && name == "from"))
        continue;
      for (const QString &item : line.section(':', 1).split(',')) {
        const QString one = item.trimmed();
        if (one.contains('@')) uses[one] += 1;
      }
    }
    QList<QPair<int, QString>> order;
    for (auto it = uses.cbegin(); it != uses.cend(); ++it)
      order << qMakePair(it.value(), it.key());
    std::sort(order.begin(), order.end(),
              [](const auto &a, const auto &b) { return a.first > b.first; });
    QString text;
    for (int i = 0; i < order.size() && i < history_max_; ++i)
      text += QString::number(order[i].first) + '\t' + order[i].second + '\n';
    writeFile(historyPath(), text);
  }

  QStringList candidates() {
    QStringList found;
    QHash<QString, int> uses;
    if (complete_history_) {
      uses = loadHistory();
      found = uses.keys();
    }
    if (complete_book_) {
      loadBook();
      loadRemote();
      for (const Contact &c : contacts_) {
        if (!c.nickname.isEmpty()) found << c.nickname;
        if (c.address.contains(',') || !c.address.contains('@')) continue;  // a group
        found << (c.name.isEmpty() ? c.address : c.name + " <" + c.address + ">");
      }
      for (const RemoteContact &c : remote_)
        found << (c.name.isEmpty() ? c.address : c.name + " <" + c.address + ">");
    }
    found.removeDuplicates();
    if (complete_alpha_)
      found.sort(Qt::CaseInsensitive);
    else
      std::stable_sort(found.begin(), found.end(), [&uses](const QString &a, const QString &b) {
        return uses.value(a) > uses.value(b);
      });
    return found;
  }

  // The word being typed on a To, Cc or Bcc line, and where it starts.
  static bool addressToken(QTextEdit *text, QString *token, int *start) {
    const QTextCursor cursor = text->textCursor();
    const QTextBlock block = cursor.block();
    for (QTextBlock b = text->document()->begin(); b.isValid() && b != block; b = b.next())
      if (b.text().trimmed().isEmpty()) return false;  // the body
    const QString line = block.text();
    const QString name = line.section(':', 0, 0).trimmed().toLower();
    if (name != "to" && name != "cc" && name != "bcc") return false;
    const int at = cursor.positionInBlock();
    const int from = qMax(line.lastIndexOf(',', at - 1), line.indexOf(':')) + 1;
    const QString word = line.mid(from, at - from);
    int lead = 0;
    while (lead < word.size() && word[lead].isSpace()) ++lead;
    *token = word.mid(lead).trimmed();
    *start = block.position() + from + lead;
    return !token->isEmpty();
  }

  void addCompletion(QTextEdit *text) {
    auto *completer = new QCompleter(text);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setModelSorting(QCompleter::UnsortedModel);
    completer->setWidget(text);
    auto *model = new QStringListModel(completer);
    completer->setModel(model);
    auto *timer = new QTimer(text);
    timer->setSingleShot(true);
    auto busy = std::make_shared<bool>(false);
    QObject::connect(completer, QOverload<const QString &>::of(&QCompleter::activated),
                     text, [text, busy](const QString &chosen) {
      QString token;
      int start = 0;
      if (!addressToken(text, &token, &start)) return;
      *busy = true;
      // From the token's start to past what was filled in, if anything.
      const QTextCursor now = text->textCursor();
      QTextCursor cursor = now;
      cursor.setPosition(start);
      cursor.setPosition(qMax(now.position(), now.anchor()), QTextCursor::KeepAnchor);
      cursor.insertText(chosen);
      text->setTextCursor(cursor);
      *busy = false;
    });
    QObject::connect(timer, &QTimer::timeout, text, [this, text, completer, model, busy] {
      QString token;
      int start = 0;
      if (!addressToken(text, &token, &start)) return;
      model->setStringList(candidates());
      completer->setCompletionPrefix(token);
      if (completer->completionCount() == 0) return;
      // Not "just list": the first match that begins so is filled in, the
      // rest selected, so that typing on replaces it.
      // What is written is already a whole candidate, a nickname say: left
      // as it is.
      bool whole = false;
      for (const QString &one : model->stringList())
        if (one.compare(token, Qt::CaseInsensitive) == 0) whole = true;
      if (!list_only_ && !whole) {
        const QString first = completer->currentCompletion();
        if (first.startsWith(token, Qt::CaseInsensitive) && first.size() > token.size()) {
          *busy = true;
          // The match as written in the book, its rest selected.
          QTextCursor cursor = text->textCursor();
          const int at = cursor.position();
          cursor.setPosition(start);
          cursor.setPosition(at, QTextCursor::KeepAnchor);
          cursor.insertText(first);
          cursor.setPosition(start + int(first.size()));
          cursor.setPosition(start + int(token.size()), QTextCursor::KeepAnchor);
          text->setTextCursor(cursor);
          *busy = false;
        }
      }
      if (complete_dropdown_) {
        QRect place = text->cursorRect();
        place.setWidth(qMax(320, text->width() / 2));
        completer->complete(place);
      }
    });
    // Only what is typed or pasted: the spelling highlighter's colouring
    // changes the document too, with as many characters added as removed.
    QObject::connect(text->document(), &QTextDocument::contentsChange, text,
                     [this, text, timer, busy](int, int removed, int added) {
      if (*busy) return;
      if (added <= removed) {
        timer->stop();
        return;
      }
      if (!complete_history_ && !complete_book_) return;
      QString token;
      int start = 0;
      if (!addressToken(text, &token, &start)) {
        timer->stop();
        return;
      }
      timer->start(qMax(0, complete_delay_));
    });
  }

  // ------- Options > Attachments: saving the ones received

  // A name of the sender's as a plain file name: no directory, no leading
  // dot, no control character.
  static QString safeName(const QString &given) {
    QString name = given.section('/', -1).section('\\', -1);
    QString clean;
    for (const QChar ch : name)
      if (ch.unicode() >= 32 && ch.unicode() != 127) clean += ch;
    while (clean.startsWith('.')) clean.remove(0, 1);
    clean = clean.trimmed().left(200);
    return clean.isEmpty() ? QString("attachment") : clean;
  }

  QList<QPair<QString, QByteArray>> attachmentsOf(int folder, int id) {
    QByteArray blob(80 << 20, Qt::Uninitialized);
    blob.truncate(qMax(0, cb_.attachments(folder, id, blob.data(), blob.size())));
    QList<QPair<QString, QByteArray>> found;
    qsizetype at = 0;
    while (at < blob.size()) {
      const qsizetype a = blob.indexOf('\0', at);
      const qsizetype b = a < 0 ? -1 : blob.indexOf('\0', a + 1);
      if (b < 0) break;
      bool ok = false;
      const qsizetype length = blob.mid(a + 1, b - a - 1).toLongLong(&ok);
      if (!ok || length < 0 || b + 1 + length > blob.size()) break;
      found << qMakePair(QString::fromUtf8(blob.mid(at, a - at)), blob.mid(b + 1, length));
      at = b + 1 + length;
    }
    return found;
  }

  // Saved files are listed by the Message-ID they came with, for Empty Trash.
  bool saveAttachment(int folder, int id, const QString &path, const QByteArray &bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        file.write(bytes) != bytes.size()) {
      logf("ERR attachment: cannot write %s", qPrintable(path));
      return false;
    }
    file.close();
    const QString key = header(folder, id, "message-id").trimmed();
    if (!key.isEmpty()) {
      QFile list(dataPath("saved-attachments"));
      QDir().mkpath(QFileInfo(list).path());
      if (list.open(QIODevice::Append)) list.write((key + '\t' + path + '\n').toUtf8());
    }
    return true;
  }

  QString freePath(const QString &dir, const QString &name) const {
    QString path = dir + "/" + name;
    const QFileInfo info(name);
    for (int n = 2; QFileInfo::exists(path); ++n)
      path = dir + "/" + info.completeBaseName() + QString(" (%1)").arg(n) +
             (info.suffix().isEmpty() ? QString() : "." + info.suffix());
    return path;
  }

  // Where opened attachments are written, emptied at every start.
  static QString openedPath() {
    return QString::fromLocal8Bit(qgetenv("HOME")) + "/.cache/Hyades/attachments";
  }

  // A program or a script, by its name or by its first bytes: these are
  // never opened from a message, only saved.
  static bool runnable(const QString &name, const QByteArray &bytes) {
    static const QStringList endings = {
        "exe", "com", "bat", "cmd", "msi", "scr", "pif", "cpl", "msc", "hta",
        "vbs", "vbe", "js", "jse", "wsf", "wsh", "ps1", "psm1", "reg", "lnk",
        "sh", "bash", "zsh", "csh", "ksh", "fish", "run", "bin", "out",
        "appimage", "desktop", "jar", "py", "pyc", "pl", "rb", "php", "lua",
        "deb", "rpm", "apk", "snap", "flatpakref", "flatpak", "command", "app",
        "dmg", "pkg", "elf", "so", "ko", "service", "action", "workflow"};
    if (endings.contains(QFileInfo(name).suffix().toLower())) return true;
    return bytes.startsWith("\x7f" "ELF") || bytes.startsWith("#!") ||
           bytes.startsWith("MZ");
  }

  // Opens an attachment with the desktop's program for it, from a private
  // copy under ~/.cache; programs and scripts are refused.
  void openAttachment(int folder, int id, int index) {
    const auto all = attachmentsOf(folder, id);
    if (index < 0 || index >= all.size()) return;
    const QString name = safeName(all[index].first);
    if (runnable(name, all[index].second)) {
      logf("attachment not opened, a program: %s", qPrintable(name));
      QMessageBox::warning(&window_, "Open Attachment",
                           name + " is a program or a script: it is not opened "
                                  "from a message. Save it, if you trust it.");
      return;
    }
    QDir().mkpath(openedPath());
    QFile::setPermissions(openedPath(), QFile::ReadOwner | QFile::WriteOwner |
                                            QFile::ExeOwner);
    // A directory of its own, so that the name stays the sender's.
    QTemporaryDir place(openedPath() + "/XXXXXX");
    place.setAutoRemove(false);
    const QString path = place.path() + "/" + name;
    QFile file(path);
    if (!place.isValid() || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        file.write(all[index].second) != all[index].second.size()) {
      logf("ERR attachment: cannot write %s", qPrintable(path));
      say("Cannot write " + path);
      return;
    }
    file.close();
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    logf("attachment opened: %s", qPrintable(name));
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
      say("No program opens " + name);
  }

  // File > Open Attachment: the open message's one, or one chosen.
  void openAttachmentOfCurrent() {
    int folder = 0, id = 0;
    if (!messages_.contains(mdi_.activeSubWindow()) || !currentMessage(&folder, &id)) {
      say("Open a message first");
      return;
    }
    const auto all = attachmentsOf(folder, id);
    if (all.isEmpty()) {
      say("This message has no attachment");
      return;
    }
    int index = 0;
    if (all.size() > 1) {
      QStringList names;
      for (const auto &f : all) names << safeName(f.first);
      bool ok = false;
      const QString chosen = QInputDialog::getItem(&window_, "Open Attachment",
                                                   "Attachment:", names, 0, false, &ok);
      if (!ok) return;
      index = int(names.indexOf(chosen));
    }
    openAttachment(folder, id, index);
  }

  QToolButton *attachmentButton(QHBoxLayout *bar, int folder, int id) {
    QToolButton *button = barButton(bar, "Attachments");
    auto *menu = new QMenu(button);
    button->setMenu(menu);
    button->setPopupMode(QToolButton::InstantPopup);
    QObject::connect(menu, &QMenu::aboutToShow, button, [this, menu, folder, id] {
      menu->clear();
      const auto files = attachmentsOf(folder, id);
      if (files.isEmpty()) {
        menu->addAction("(none)")->setEnabled(false);
        return;
      }
      QObject::connect(menu->addAction("Save All in " + attach_dir_), &QAction::triggered,
                       &window_, [this, folder, id] {
        QDir().mkpath(attach_dir_);
        int saved = 0;
        const auto all = attachmentsOf(folder, id);
        for (const auto &f : all)
          saved += saveAttachment(folder, id, freePath(attach_dir_, safeName(f.first)),
                                  f.second);
        logf("attachments: %d of %d saved", saved, int(all.size()));
        say(QString("Saved %1 of %2 attachments in %3").arg(saved).arg(all.size())
                .arg(attach_dir_));
      });
      menu->addSeparator();
      for (int i = 0; i < files.size(); ++i) {
        const QString name = safeName(files[i].first);
        QMenu *one = menu->addMenu(menuLabel(name));
        QAction *open = one->addAction("Open");
        if (runnable(name, files[i].second)) {
          open->setText("Open (a program: save it only)");
          open->setEnabled(false);
        }
        QObject::connect(open, &QAction::triggered, &window_,
                         [this, folder, id, i] { openAttachment(folder, id, i); });
        QObject::connect(one->addAction("Save As..."), &QAction::triggered,
                         &window_, [this, folder, id, i, name] {
          QDir().mkpath(attach_dir_);
          const QString path = QFileDialog::getSaveFileName(
              &window_, "Save Attachment", freePath(attach_dir_, name));
          if (path.isEmpty()) return;
          QFile::remove(path);  // the dialog asked already
          const auto all = attachmentsOf(folder, id);
          if (i < all.size() && saveAttachment(folder, id, path, all[i].second))
            say("Saved " + path);
        });
      }
    });
    return button;
  }

  // Options > Attachments, "Delete attachments when emptying Trash".
  void forgetSavedAttachments(int trash) {
    long total_k = 0;
    const int rows = cb_.open(trash, &total_k);
    QSet<QString> going;
    for (int row = 0; row < rows; ++row)
      going << header(trash, cb_.id_of(trash, row), "message-id").trimmed();
    going.remove(QString());
    if (going.isEmpty()) return;
    QString kept;
    int removed = 0;
    for (const QString &line : fileText(dataPath("saved-attachments")).split('\n')) {
      if (line.isEmpty()) continue;
      if (going.contains(line.section('\t', 0, 0))) {
        if (QFile::remove(line.section('\t', 1))) ++removed;
      } else {
        kept += line + '\n';
      }
    }
    writeFile(dataPath("saved-attachments"), kept);
    logf("empty trash: %d saved attachments removed", removed);
  }

  // Edit > Check Spelling: word by word through the body, from the top.
  void checkSpelling() {
    Composer *c = activeComposer();
    if (!c) {
      say("Check Spelling works on a message being written");
      return;
    }
    if (!speller.ready()) {
      say("No dictionary: install a hunspell dictionary, such as hunspell-en-us");
      return;
    }
    QTextEdit *text = c->text;
    QDialog dialog(&window_);
    dialog.setWindowTitle("Check Spelling");
    auto *form = new QFormLayout(&dialog);
    auto *word = new QLabel;
    auto *change = new QLineEdit;
    auto *list = new QListWidget;
    form->addRow("Not in dictionary:", word);
    form->addRow("Change to:", change);
    form->addRow("Suggestions:", list);
    auto *buttons = new QDialogButtonBox;
    QPushButton *replace = buttons->addButton("Replace", QDialogButtonBox::ActionRole);
    QPushButton *skip = buttons->addButton("Ignore", QDialogButtonBox::ActionRole);
    QPushButton *skip_all = buttons->addButton("Ignore All", QDialogButtonBox::ActionRole);
    QPushButton *learn = buttons->addButton("Add", QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(list, &QListWidget::currentTextChanged, change, &QLineEdit::setText);
    int block_at = -1, from = 0;
    // The next misspelled word after the block and column reached, selected.
    const auto next = [&]() -> bool {
      bool body = false;
      for (QTextBlock block = text->document()->begin(); block.isValid();
           block = block.next()) {
        if (!body) {
          if (block.text().trimmed().isEmpty()) body = true;
          continue;
        }
        if (block.blockNumber() < block_at) continue;
        for (const auto &bad : misspelled(block.text())) {
          if (block.blockNumber() == block_at && bad.first < from) continue;
          QTextCursor cursor(block);
          cursor.setPosition(block.position() + bad.first);
          cursor.setPosition(block.position() + bad.first + bad.second,
                             QTextCursor::KeepAnchor);
          text->setTextCursor(cursor);
          text->ensureCursorVisible();
          block_at = block.blockNumber();
          from = bad.first + bad.second;
          const QString w = cursor.selectedText();
          word->setText("<b>" + w.toHtmlEscaped() + "</b>");
          list->clear();
          list->addItems(speller.suggestions(w));
          change->setText(list->count() > 0 ? list->item(0)->text() : w);
          return true;
        }
      }
      return false;
    };
    const auto go_on = [&] {
      if (!next()) {
        dialog.accept();
        say("Spelling checked");
      }
    };
    QObject::connect(replace, &QPushButton::clicked, &dialog, [&] {
      QTextCursor cursor = text->textCursor();
      const int grew = int(change->text().size() - cursor.selectedText().size());
      cursor.insertText(change->text());
      from += grew;
      go_on();
    });
    QObject::connect(skip, &QPushButton::clicked, &dialog, [&] { go_on(); });
    QObject::connect(skip_all, &QPushButton::clicked, &dialog, [&] {
      speller.ignore(text->textCursor().selectedText());
      go_on();
    });
    QObject::connect(learn, &QPushButton::clicked, &dialog, [&] {
      speller.add(text->textCursor().selectedText());
      go_on();
    });
    if (!next()) {
      say("No misspellings found");
      return;
    }
    dialog.exec();
    rehighlightAll();
  }

  void rehighlightAll() {
    for (const auto &entry : composers_)
      if (auto *h = entry.text->document()->findChild<QSyntaxHighlighter *>()) h->rehighlight();
  }

  // Standard and Alternate where they always were; the others, named by
  // the user as in Eudora's Signatures window, one file each in signatures/.
  QString signaturePath(const QString &choice) const {
    const QString name = choice.toLower();
    if (name == "standard" || name == "alternate") return dataPath("signature-" + name);
    return dataPath("signatures/") + choice;
  }

  QString signatureText(const QString &choice) const {
    if (choice.isEmpty() || choice.toLower() == "none") return QString();
    return fileText(signaturePath(choice));
  }

  // Every signature, Standard and Alternate first, then the named ones.
  QStringList signatureNames() const {
    QStringList names{"Standard", "Alternate"};
    for (const QString &file : QDir(dataPath("signatures")).entryList(QDir::Files, QDir::Name))
      if (!file.endsWith(".html") && !file.startsWith('.')) names << file;
    return names;
  }

  // A name for a new signature, or why not.
  QString badSignatureName(const QString &name) const {
    if (name.isEmpty()) return "A signature needs a name";
    if (name.size() > 64) return "At most 64 characters";
    if (name.contains('/') || name.startsWith('.') || name.endsWith(".html"))
      return "No /, no . at the start, no .html at the end";
    // A named list: a range-for over "signatureNames() << x" would walk a
    // reference to a temporary already destroyed.
    const QStringList taken_names = signatureNames() << "None";
    for (const QString &taken : taken_names)
      if (taken.compare(name, Qt::CaseInsensitive) == 0) return "There is a signature " + taken;
    return {};
  }

  // Options > Composing Mail, "Word wrap": lines of the body over 76
  // characters break at a space; quoted lines stay as they are.
  static QString wrapped(const QString &sheet) {
    const int split = sheet.indexOf("\n\n");
    if (split < 0) return sheet;
    QStringList out;
    for (QString line : sheet.mid(split + 2).split('\n')) {
      while (line.size() > 76 && !line.startsWith('>')) {
        const int cut = line.lastIndexOf(' ', 76);
        if (cut <= 0) break;
        out << line.left(cut);
        line = line.mid(cut + 1);
      }
      out << line;
    }
    return sheet.left(split + 2) + out.join('\n');
  }

  // The window size of Options > Viewing Mail, in characters and lines.
  QSize windowSize() const {
    const QFontMetrics metrics(sheetFont());
    const int w = metrics.averageCharWidth() * win_width_ + 48;
    const int h = metrics.lineSpacing() * win_height_ + 80;
    return QSize(qMin(w, qMax(320, mdi_.width() - 30)),
                 qMin(h, qMax(240, mdi_.height() - 30)));
  }

  // Options > Composing Mail, "Default Stationery".
  void newMessage() {
    if (!default_stationery_.isEmpty()) {
      const QString sheet = fileText(dataPath("stationery/" + default_stationery_));
      if (!sheet.isEmpty()) {
        compose("", "", "", 0, -1, -1, -1, sheet, "", 3,
                fileText(dataPath("stationery-html/" + default_stationery_)));
        return;
      }
    }
    compose("", "", "");
  }

  void applyReplyKeys() {
    if (!reply_action_ || !reply_all_action_) return;
    reply_action_->setShortcut(ctrl_r_all_ ? QKeySequence()
                                           : QKeySequence(Qt::CTRL | Qt::Key_R));
    reply_all_action_->setShortcut(ctrl_r_all_ ? QKeySequence(Qt::CTRL | Qt::Key_R)
                                               : QKeySequence());
  }

  void attachFile() {
    Composer *c = activeComposer();
    if (!c) {
      say("Attach from the message being written");
      return;
    }
    const QString path = QFileDialog::getOpenFileName(&window_, "Attach File");
    if (path.isEmpty()) return;
    QTextDocument *doc = c->text->document();
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
      if (block.text().trimmed().isEmpty()) break;
      if (block.text().startsWith("Attached:", Qt::CaseInsensitive)) {
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::EndOfBlock);
        const bool empty = block.text().trimmed().size() == 9;
        cursor.insertText((empty ? "" : "; ") + path);
        return;
      }
    }
    say("The sheet has no Attached line");
  }

  // Eudora: a ">" before each line if the text has no styles, an excerpt
  // bar if it has.
  void pasteQuotation() {
    Composer *c = activeComposer();
    if (!c) return;
    const QMimeData *data = QApplication::clipboard()->mimeData();
    QTextCursor cursor = c->text->textCursor();
    if (!data || !data->hasHtml() || c->text->inHeader(cursor)) {
      c->text->insertPlainText(quoted(QApplication::clipboard()->text()));
      return;
    }
    const int depth = styled::depthOf(cursor.block());
    cursor.beginEditBlock();
    if (!cursor.block().text().isEmpty()) cursor.insertBlock();
    styled::insertHtml(cursor, data->html(), false, depth + 1);
    cursor.insertBlock(QTextBlockFormat(), QTextCharFormat());
    styled::setDepth(cursor, depth);
    cursor.endEditBlock();
    c->text->setTextCursor(cursor);
  }

  // The styled text with the focus, or the active sheet's.
  styled::Edit *activeStyled() {
    if (auto *e = dynamic_cast<styled::Edit *>(QApplication::focusWidget())) return e;
    Composer *c = activeComposer();
    return c ? c->text : nullptr;
  }

  // The addresses of a sheet's To, Cc and Bcc, nicknames opened, lower case.
  QStringList recipientsOf(const QString &sheet) {
    QStringList out;
    loadBook();
    std::function<void(const QString &, int)> take = [&](const QString &item, int depth) {
      const QString t = item.trimmed();
      if (t.isEmpty() || depth > 5) return;
      const int lt = t.lastIndexOf('<'), gt = t.indexOf('>', lt + 1);
      const QString bare = lt >= 0 && gt > lt ? t.mid(lt + 1, gt - lt - 1).trimmed() : t;
      if (bare.contains('@')) {
        out << bare.toLower();
        return;
      }
      for (const Contact &k : contacts_)
        if (k.nickname.compare(bare, Qt::CaseInsensitive) == 0) {
          for (const QString &part : k.address.split(',')) take(part, depth + 1);
          return;
        }
    };
    for (const QString &line : sheet.split('\n')) {
      if (line.trimmed().isEmpty()) break;
      const QString field = line.section(':', 0, 0).trimmed().toLower();
      if (field == "to" || field == "cc" || field == "bcc")
        for (const QString &item : line.section(':', 1).split(',')) take(item, 0);
    }
    out.removeDuplicates();
    return out;
  }

  static QStringList listOf(const QString &text) {
    QStringList out;
    for (const QString &part : text.split(',', Qt::SkipEmptyParts))
      if (!part.trimmed().isEmpty()) out << part.trimmed().toLower();
    return out;
  }

  static bool inDomains(const QString &address, const QStringList &domains) {
    const QString host = address.section('@', -1);
    for (const QString &d : domains)
      if (host == d || host.endsWith("." + d)) return true;
    return false;
  }

  // Content Concentrator, as Eudora's: a message with what the writer added
  // alone; the quotation and its "wrote:" line become one line telling how
  // much was there, and so does the signature; runs of empty lines, one.
  static QString concentrated(const QString &body) {
    const QStringList lines = body.split('\n');
    QStringList out;
    int k = 0;
    const auto quoted = [](const QString &line) { return line.trimmed().startsWith('>'); };
    while (k < lines.size()) {
      const QString &line = lines[k];
      if (line == "-- ") {
        int left = int(lines.size()) - k - 1;
        while (left > 0 && lines[k + left].trimmed().isEmpty()) --left;
        out << QString("[signature, %1 lines]").arg(left);
        break;
      }
      const bool says = (line.trimmed().endsWith("wrote:") || line.trimmed().endsWith("scritto:")) &&
                        k + 1 < lines.size() && (quoted(lines[k + 1]) ||
                        (k + 2 < lines.size() && lines[k + 1].trimmed().isEmpty() && quoted(lines[k + 2])));
      if (quoted(line) || says) {
        int n = 0;
        if (says) ++k;
        while (k < lines.size() && (quoted(lines[k]) || (lines[k].trimmed().isEmpty() && k + 1 < lines.size() && quoted(lines[k + 1])))) {
          if (quoted(lines[k])) ++n;
          ++k;
        }
        out << QString("[... %1 quoted lines ...]").arg(n);
        continue;
      }
      if (line.trimmed().isEmpty() && !out.isEmpty() && out.last().trimmed().isEmpty()) {
        ++k;
        continue;
      }
      out << line;
      ++k;
    }
    return out.join('\n');
  }

  // MoodWatch, as Eudora's: how a text may be read, 0 (calm) to 3 (a flame),
  // from words that wound, in English and Italian, and from shouting (most
  // letters capitals, runs of !). Quoted lines and the signature are not
  // the writer's own and do not count. What was found goes in found.
  static int moodOf(const QString &body, QStringList *found = nullptr) {
    static const QStringList words = {
        "idiot", "idiots", "stupid", "moron", "morons", "imbecile", "dumbass", "jerk",
        "shut up", "hate you", "screw you", "damn you", "loser", "pathetic", "useless",
        "crap", "bullshit", "shit", "fuck", "fucking", "fucked", "asshole", "bastard", "bitch",
        "idiota", "idioti", "stupido", "stupida", "cretino", "cretina", "imbecille",
        "deficiente", "coglione", "coglioni", "stronzo", "stronza", "cazzo", "merda",
        "vaffanculo", "fanculo", "testa di cazzo", "pezzo di merda", "ti odio", "taci",
        "sta zitto", "stai zitto", "fallito", "incompetente"};
    QString own;
    for (const QString &line : body.split('\n')) {
      if (line == "-- ") break;
      if (!line.trimmed().startsWith('>')) own += line + '\n';
    }
    const QString low = own.toLower();
    int hits = 0;
    for (const QString &w : words) {
      const QRegularExpression re("(^|[^\\p{L}])" + QRegularExpression::escape(w) + "($|[^\\p{L}])");
      const int n = int(low.count(re));
      if (n > 0) {
        hits += n;
        if (found) *found << w;
      }
    }
    int letters = 0, capitals = 0;
    for (const QChar ch : own)
      if (ch.isLetter()) {
        ++letters;
        if (ch.isUpper()) ++capitals;
      }
    if (letters >= 40 && capitals * 10 >= letters * 6) {
      ++hits;
      if (found) *found << "shouting in capitals";
    }
    if (own.contains("!!!")) {
      ++hits;
      if (found) *found << "!!!";
    }
    return hits == 0 ? 0 : hits == 1 ? 1 : hits <= 3 ? 2 : 3;
  }

  // Message > Mood: MoodWatch's reading of the message being written, open,
  // or chosen.
  void tellMood() {
    QString body;
    if (Composer *c = activeComposer()) {
      body = styled::plainBody(c->text->document(), true);
    } else {
      int folder = 0, id = 0;
      if (!currentMessage(&folder, &id)) {
        say("Mood works on a message");
        return;
      }
      body = messageText(folder, id);
    }
    QStringList found;
    const int mood = moodOf(body, &found);
    static const char *const names[] = {"calm", "a little heated", "heated", "a flame"};
    say(QString("MoodWatch: %1 (%2 of 3)%3")
            .arg(names[mood])
            .arg(mood)
            .arg(found.isEmpty() ? QString() : ": " + found.mid(0, 6).join(", ")));
  }

  // Options > BossWatch, as Eudora's: why a message about to be queued asks
  // first; empty, it goes as always.
  QStringList bossWatch(const QString &sheet, bool to_all) {
    QStringList why;
    const QStringList to = recipientsOf(sheet);
    const QStringList boss = listOf(boss_list_);
    QStringList listed, outside, inside;
    for (const QString &a : to) {
      if (boss.contains(a)) listed << a;
      if (boss_warn_outside_ && !boss_outside_.isEmpty() && !inDomains(a, listOf(boss_outside_)))
        outside << a;
      if (boss_warn_inside_ && !boss_inside_.isEmpty() && inDomains(a, listOf(boss_inside_)))
        inside << a;
    }
    if (!listed.isEmpty()) why << "goes to addresses on your BossWatch list: " + listed.join(", ");
    if (!outside.isEmpty()) why << "goes outside your domains: " + outside.mid(0, 5).join(", ");
    if (!inside.isEmpty()) why << "goes inside the domains you watch: " + inside.mid(0, 5).join(", ");
    if (boss_many_ > 0 && to.size() > boss_many_)
      why << QString("goes to %1 recipients, more than %2").arg(to.size()).arg(boss_many_);
    if (boss_reply_all_ && to_all) why << "is a Reply to All";
    return why;
  }

  // Tools > Statistics, as Eudora's: counts by day in statistics.ini.
  QString statsPath() const { return dataPath("statistics.ini"); }

  void countStat(const char *what, int by = 1) {
    if (by <= 0) return;
    QSettings stats(statsPath(), QSettings::IniFormat);
    const QString key = QDate::currentDate().toString(Qt::ISODate) + "/" + what;
    stats.setValue(key, stats.value(key, 0).toInt() + by);
  }

  void openStatistics() {
    const QSettings stats(statsPath(), QSettings::IniFormat);
    const QStringList kinds = {"received", "sent", "new", "replies", "forwards", "redirects", "deleted"};
    const QDate today = QDate::currentDate();
    struct Span {
      QString name;
      QDate from;
    };
    const QList<Span> spans = {{"Today", today},
                               {"Last 7 days", today.addDays(-6)},
                               {"This month", QDate(today.year(), today.month(), 1)},
                               {"This year", QDate(today.year(), 1, 1)},
                               {"Since the start", QDate(1970, 1, 1)}};
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QTableWidget *grid = table({"", "Received", "Sent", "New", "Replies", "Forwards", "Redirects", "Deleted"});
    grid->setRowCount(spans.size());
    for (int r = 0; r < spans.size(); ++r) {
      QStringList cells{spans[r].name};
      for (const QString &kind : kinds) {
        long total = 0;
        for (const QString &day : stats.childGroups()) {
          const QDate d = QDate::fromString(day, Qt::ISODate);
          if (d.isValid() && d >= spans[r].from && d <= today)
            total += stats.value(day + "/" + kind, 0).toLongLong();
        }
        cells << QString::number(total);
      }
      fill(grid, r, cells);
    }
    grid->setColumnWidth(0, 120);
    outer->addWidget(grid);
    outer->addWidget(new QLabel("Counted on this machine, from rc10 on; nothing leaves it."));
    QMdiSubWindow *sub = child(page, "Statistics", grid);
    sub->resize(720, 260);
  }

  // Window > Tile Horizontal / Vertical: the windows not minimized, one
  // under the other or side by side, filling the area.
  void tileWindows(bool horizontal) {
    QList<QMdiSubWindow *> subs;
    for (QMdiSubWindow *sub : mdi_.subWindowList(QMdiArea::StackingOrder))
      if (sub->isVisible() && !sub->isMinimized()) subs << sub;
    if (subs.isEmpty()) return;
    const QRect area = mdi_.viewport()->rect();
    const int n = int(subs.size());
    for (int k = 0; k < n; ++k) {
      QMdiSubWindow *sub = subs[k];
      if (sub->isMaximized()) sub->showNormal();
      if (horizontal) {
        const int h = area.height() / n;
        sub->setGeometry(0, k * h, area.width(), k == n - 1 ? area.height() - k * h : h);
      } else {
        const int w = area.width() / n;
        sub->setGeometry(k * w, 0, k == n - 1 ? area.width() - k * w : w, area.height());
      }
    }
  }

  // Window > Arrange Icons: the minimized windows in a row at the bottom.
  void arrangeIcons() {
    const QRect area = mdi_.viewport()->rect();
    int x = 0, y = area.bottom();
    for (QMdiSubWindow *sub : mdi_.subWindowList()) {
      if (!sub->isMinimized()) continue;
      const QSize size = sub->size();
      if (x > 0 && x + size.width() > area.width()) {
        x = 0;
        y -= size.height();
      }
      sub->move(x, y - size.height() + 1);
      x += size.width();
    }
  }

  // Help > Tip of the Day, as Eudora's, also at start unless turned off.
  static const QStringList &tips() {
    static const QStringList all = {
        "Drag a Wazoo tab (Mailboxes, Signatures, Address Book...) onto another group, or "
        "onto the empty area, to arrange the tool windows as you like.",
        "Filters by similarity learn from you: move messages into your mailboxes by hand, at "
        "least ten in each and a hundred in all, and new mail like them goes there by itself.",
        "Message > Change > Queueing sends a queued message on or after a date and time.",
        "Ctrl+, on a To line completes the name you began into its address book entry.",
        "Find Messages has Save Search: Edit > Find > Find Messages Using runs it again.",
        "Message > Undelete puts the messages chosen in Trash back where they came from.",
        "Right-click a signature or a stationery for New, Rename and Delete.",
        "Task Errors keeps what went wrong in the background until you delete it.",
        "Work Offline (File menu) keeps Hyades off the network until you say.",
        "Shift with Send swaps Send Immediately and Queue For Delivery for that message.",
    };
    return all;
  }

  void tipOfTheDay() {
    QSettings o("Hyades", "Hyades");
    int next = o.value("help/tip", 0).toInt();
    QDialog dialog(&window_);
    dialog.setWindowTitle("Tip of the Day");
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QLabel;
    text->setWordWrap(true);
    text->setMinimumSize(380, 90);
    layout->addWidget(text);
    auto *startup = new QCheckBox("Show tips at startup");
    startup->setChecked(o.value("help/tips", true).toBool());
    layout->addWidget(startup);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QPushButton *more = buttons->addButton("Next Tip", QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    const auto show = [&] {
      text->setText(tips()[next % tips().size()]);
      next = (next + 1) % int(tips().size());
    };
    show();
    QObject::connect(more, &QPushButton::clicked, &dialog, show);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
    o.setValue("help/tip", next);
    o.setValue("help/tips", startup->isChecked());
  }

  // Help > Insert System Configuration, as Eudora's: what a bug report
  // needs, in the message being written.
  void insertSystemConfiguration() {
    Composer *c = activeComposer();
    if (!c) {
      say("Insert System Configuration works in a message being written");
      return;
    }
    const QString text =
        QString("Hyades %1, Qt %2, %3 (%4 %5), %6\n")
            .arg(HY_VERSION, qVersion(), QSysInfo::prettyProductName(), QSysInfo::kernelType(),
                 QSysInfo::kernelVersion(), QGuiApplication::platformName());
    QTextCursor cursor = c->text->textCursor();
    if (c->text->inHeader(cursor)) cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    c->text->setTextCursor(cursor);
  }

  // Edit > Text > Format Painter, as Eudora's: the first time it takes the
  // styles where the cursor is, the second gives them to the text chosen.
  void formatPainter() {
    styled::Edit *e = activeStyled();
    if (!e || e->inHeader(e->textCursor())) {
      say("Format Painter works in the body of a message being written");
      return;
    }
    QTextCursor c = e->textCursor();
    if (!painting_ || !c.hasSelection()) {
      painter_ = c.charFormat();
      painting_ = true;
      say("Styles taken: choose the text, then Format Painter again");
      return;
    }
    c.setCharFormat(painter_);
    e->setTextCursor(c);
    painting_ = false;
    say("Styles given");
  }

  // Edit > Clear: the text chosen goes, without passing by the clipboard.
  void clearSelection() {
    QWidget *w = QApplication::focusWidget();
    if (auto *line = qobject_cast<QLineEdit *>(w)) {
      line->del();
    } else if (auto *text = qobject_cast<QTextEdit *>(w)) {
      if (!text->isReadOnly()) text->textCursor().removeSelectedText();
    } else if (auto *plain = qobject_cast<QPlainTextEdit *>(w)) {
      if (!plain->isReadOnly()) plain->textCursor().removeSelectedText();
    }
  }

  void insertText(const QString &text) {
    QWidget *w = QApplication::focusWidget();
    if (auto *line = qobject_cast<QLineEdit *>(w)) {
      line->insert(text);
      return;
    }
    styled::Edit *e = activeStyled();
    if (!e) {
      say("Insert works where text is written");
      return;
    }
    e->textCursor().insertText(text);
    e->setFocus();
  }

  // Edit > Finish Address Book Entry (Ctrl+,): on a To, Cc or Bcc line, the
  // name begun before the cursor becomes the entry it is the start of, if
  // only one; otherwise the candidates are told.
  void finishEntry() {
    Composer *c = activeComposer();
    if (!c) {
      say("Finish Address Book Entry works in a message being written");
      return;
    }
    QTextCursor cursor = c->text->textCursor();
    const QString line = cursor.block().text();
    const QString field = line.section(':', 0, 0).trimmed().toLower();
    if (!c->text->inHeader(cursor) || (field != "to" && field != "cc" && field != "bcc")) {
      say("Finish Address Book Entry works on a To, Cc or Bcc line");
      return;
    }
    const int at = cursor.positionInBlock();
    const int start = qMax(line.lastIndexOf(',', at - 1), line.indexOf(':')) + 1;
    const QString begun = line.mid(start, at - start).trimmed();
    if (begun.isEmpty()) return;
    loadBook();
    QList<int> found;
    for (int i = 0; i < contacts_.size(); ++i) {
      const Contact &k = contacts_[i];
      if (k.nickname.startsWith(begun, Qt::CaseInsensitive) ||
          k.name.startsWith(begun, Qt::CaseInsensitive) ||
          k.address.startsWith(begun, Qt::CaseInsensitive))
        found << i;
    }
    if (found.size() != 1) {
      QStringList names;
      for (int i : found.mid(0, 5)) names << entryText(contacts_[i]);
      say(found.isEmpty() ? "No address book entry begins with " + begun
                          : QString("%1 entries begin with %2: %3%4")
                                .arg(found.size())
                                .arg(begun, names.join(", "),
                                     found.size() > 5 ? QString("...") : QString()));
      return;
    }
    const int leading = line.mid(start, at - start).size() - line.mid(start, at - start).trimmed().size();
    cursor.setPosition(cursor.block().position() + start + leading);
    cursor.setPosition(cursor.block().position() + at, QTextCursor::KeepAnchor);
    cursor.insertText(entryText(contacts_[found.first()]));
    c->text->setTextCursor(cursor);
  }

  void styleCommand(styled::Command command) {
    styled::Edit *e = activeStyled();
    if (!e) {
      say("Text styles work in a message being written");
      return;
    }
    if (!styled::apply(e, command, &window_)) say("Text styles go in the body, not on the header lines");
  }

  void styleSize(int index) {
    styled::Edit *e = activeStyled();
    if (!e || e->inHeader(e->textCursor())) {
      say("Text styles go in the body of a message being written");
      return;
    }
    styled::setSize(e, index);
  }

  void styleFont() {
    styled::Edit *e = activeStyled();
    if (!e || e->inHeader(e->textCursor())) {
      say("Text styles go in the body of a message being written");
      return;
    }
    bool ok = false;
    const QFont chosen = QFontDialog::getFont(&ok, e->currentFont(), &window_, "Font");
    if (ok) styled::setFamily(e, chosen.family());
  }

  // Edit > Paste Special.
  void pasteSpecial(bool plain) {
    if (auto *e = activeStyled()) {
      if (plain) e->pastePlain();
      else e->paste();
      return;
    }
    editCommand("paste");
  }

  void saveStationery() {
    Composer *c = activeComposer();
    if (!c) {
      say("Save stationery from the message being written");
      return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        &window_, "Save As Stationery", "Name:", QLineEdit::Normal, c->stationery, &ok);
    if (!ok || name.trimmed().isEmpty() || name.contains('/') || name.trimmed().startsWith('.'))
      return;
    if (name.trimmed() != c->stationery && QFile::exists(dataPath("stationery/" + name.trimmed())) &&
        QMessageBox::question(&window_, "Save As Stationery",
                              "There is a stationery " + name.trimmed() + ": replace it?") !=
            QMessageBox::Yes)
      return;
    QDir().mkpath(dataPath("stationery"));
    QDir().mkpath(dataPath("stationery-html"));
    c->stationery = name.trimmed();
    QTextDocument *doc = c->text->document();
    QString heads;
    for (QTextBlock b = doc->begin(); b.isValid() && !b.text().trimmed().isEmpty(); b = b.next())
      heads += b.text() + '\n';
    writeFile(dataPath("stationery/" + name.trimmed()),
              heads + "\n" + styled::plainBody(doc, true));
    // Its styles beside it, as for the Alternate signature.
    const QString styles = dataPath("stationery-html/" + name.trimmed());
    if (styled::isStyled(doc, true, sheetFont()))
      writeFile(styles, styled::htmlBody(doc, true, sheetFont()));
    else
      QFile::remove(styles);
    say("Stationery saved: " + name.trimmed());
    refreshStationery();
  }

  QStringList stationeryNames() const {
    QStringList out;
    for (const QString &name : QDir(dataPath("stationery")).entryList(QDir::Files, QDir::Name))
      if (!name.startsWith('.')) out << name;
    return out;
  }

  // A message from the stationery, or a reply with it.
  void useStationery(const QString &name, bool as_reply, bool to_all = false) {
    const QString sheet = fileText(dataPath("stationery/" + name));
    logf("stationery: %s", qPrintable(name));
    if (as_reply)
      reply(to_all, "\n" + sheet.section("\n\n", 1));
    else
      compose("", "", "", 0, -1, -1, -1, sheet, "", 3,
              fileText(dataPath("stationery-html/" + name)));
  }

  // Eudora's Stationery window: double-click starts a message with one;
  // right-click to write a new one, change, rename or delete it.
  void buildStationery() {
    stat_list_ = new QListWidget;
    stat_list_->setContextMenuPolicy(Qt::CustomContextMenu);
    refreshStationery();
    QObject::connect(stat_list_, &QListWidget::itemActivated, &window_,
                     [this](QListWidgetItem *item) { useStationery(item->text(), false); });
    QObject::connect(stat_list_, &QWidget::customContextMenuRequested, &window_,
                     [this](const QPoint &at) {
      QListWidgetItem *item = stat_list_->itemAt(at);
      const QString name = item ? item->text() : QString();
      QMenu menu;
      QAction *with = menu.addAction("New Message With");
      QAction *reply_with = menu.addAction("Reply With");
      menu.addSeparator();
      QAction *fresh = menu.addAction("New...");
      QAction *edit = menu.addAction("Edit");
      QAction *rename = menu.addAction("Rename...");
      QAction *remove = menu.addAction("Delete");
      for (QAction *a : {with, reply_with, edit, rename, remove}) a->setEnabled(item != nullptr);
      QAction *chosen = menu.exec(stat_list_->viewport()->mapToGlobal(at));
      if (chosen == with) useStationery(name, false);
      else if (chosen == reply_with) useStationery(name, true);
      else if (chosen == fresh) newStationery();
      else if (chosen == edit) editStationery(name);
      else if (chosen == rename) renameStationery(name);
      else if (chosen == remove) deleteStationery(name);
    });
    auto *del = new QShortcut(Qt::Key_Delete, stat_list_);
    del->setContext(Qt::WidgetShortcut);
    QObject::connect(del, &QShortcut::activated, &window_, [this] {
      if (QListWidgetItem *item = stat_list_->currentItem()) deleteStationery(item->text());
    });
    wazoo_.add("stationery", "Stationery", stat_list_, left_group_, tabIcon("stationery"));
  }

  void refreshStationery() {
    if (!stat_list_) return;
    const QString current = stat_list_->currentItem() ? stat_list_->currentItem()->text() : QString();
    stat_list_->clear();
    stat_list_->addItems(stationeryNames());
    const auto found = stat_list_->findItems(current, Qt::MatchExactly);
    if (!found.isEmpty()) stat_list_->setCurrentItem(found.first());
  }

  // A message to write as the stationery, saved back with File > Save As
  // Stationery, its name already there.
  void editStationery(const QString &name) {
    useStationery(name, false);
    if (Composer *c = activeComposer()) c->stationery = name;
    say("Writing stationery " + name + ": File > Save As Stationery keeps it");
  }

  void newStationery() {
    bool ok = false;
    const QString name =
        QInputDialog::getText(&window_, "New Stationery", "Name:", QLineEdit::Normal, {}, &ok)
            .trimmed();
    if (!ok || name.isEmpty()) return;
    if (name.contains('/') || name.startsWith('.') || stationeryNames().contains(name)) {
      say(name.contains('/') || name.startsWith('.') ? "No / and no . at the start"
                                                     : "There is a stationery " + name);
      return;
    }
    compose("", "", "");
    if (Composer *c = activeComposer()) c->stationery = name;
    say("Write the stationery, then File > Save As Stationery");
  }

  void renameStationery(const QString &name) {
    bool ok = false;
    const QString to = QInputDialog::getText(&window_, "Rename Stationery", "New name:",
                                             QLineEdit::Normal, name, &ok)
                           .trimmed();
    if (!ok || to.isEmpty() || to == name) return;
    if (to.contains('/') || to.startsWith('.') || stationeryNames().contains(to)) {
      say(stationeryNames().contains(to) ? "There is a stationery " + to
                                         : "No / and no . at the start");
      return;
    }
    if (!QFile::rename(dataPath("stationery/" + name), dataPath("stationery/" + to))) {
      say("Cannot rename " + name);
      return;
    }
    QFile::rename(dataPath("stationery-html/" + name), dataPath("stationery-html/" + to));
    if (default_stationery_ == name) {
      default_stationery_ = to;
      QSettings("Hyades", "Hyades").setValue("compose/stationery", to);
    }
    for (Composer &c : composers_)
      if (c.stationery == name) c.stationery = to;
    refreshStationery();
  }

  void deleteStationery(const QString &name) {
    if (QMessageBox::question(&window_, "Delete Stationery",
                              "Delete the stationery " + name + "?") != QMessageBox::Yes)
      return;
    QFile::remove(dataPath("stationery/" + name));
    QFile::remove(dataPath("stationery-html/" + name));
    if (default_stationery_ == name) {
      default_stationery_.clear();
      QSettings("Hyades", "Hyades").setValue("compose/stationery", QString());
    }
    refreshStationery();
  }

  void fillStationery(QMenu *menu, bool as_reply, bool to_all = false) {
    menu->clear();
    const QStringList names = stationeryNames();
    if (names.isEmpty()) menu->addAction("(no stationery)")->setEnabled(false);
    for (const QString &name : names) {
      QAction *action = menu->addAction(menuLabel(name));
      QObject::connect(action, &QAction::triggered, &window_,
                       [this, name, as_reply, to_all] { useStationery(name, as_reply, to_all); });
    }
  }

  void compose(const QString &to, const QString &subject, const QString &content,
               int kind = 0, int origin_folder = -1, int origin_id = -1,
               int draft = -1, const QString &whole = "",
               const QString &cc = "", int priority = 3,
               const QString &body_html = "", const QString &excerpt = "") {
    auto *page = new QWidget;
    QVBoxLayout *outer = sheet(page);
    QHBoxLayout *bar = commandBar(outer);

    auto choice = [bar](const QStringList &items) {
      auto *box = new QComboBox;
      box->addItems(items);
      box->setFocusPolicy(Qt::NoFocus);
      bar->addWidget(box);
      return box;
    };
    QComboBox *priority_box = choice({"Highest", "High", "Normal", "Low", "Lowest"});
    priority_box->setCurrentIndex(qBound(1, priority, 5) - 1);
    QStringList signatures = signatureNames();
    signatures.insert(1, "None");  // Standard, None, Alternate, then the named ones
    QComboBox *signature = choice(signatures);
    signature->setCurrentText(kind == 1 && !reply_sig_ ? QString("None") : default_sig_);
    QComboBox *encoding = choice({"MIME", "Uuencode"});
    encoding->setCurrentIndex(uuencode_ ? 1 : 0);
    auto toggle = [this, bar](const QString &label) {
      QToolButton *button = barButton(bar, label);
      button->setCheckable(true);  // off by default, as agreed
      return button;
    };
    QToolButton *encrypt = toggle("Encrypt");
    QToolButton *sign = toggle("Sign");
    // Options > PGP: on from the start if asked; never for a redirection.
    encrypt->setChecked(encrypt_default_ && kind != 3);
    sign->setChecked(sign_default_ && kind != 3);
    encrypt->setToolTip(smime_ ? "Encrypt with S/MIME" : "Encrypt with OpenPGP");
    sign->setToolTip(smime_ ? "Sign with S/MIME" : "Sign with OpenPGP");
    bar->addStretch();
    QToolButton *save = barButton(bar, "Save");
    QToolButton *queue = barButton(bar, immediate_ ? "Send" : "Queue");
    queue->setToolTip(immediate_ ? "Send now; with Shift, queue it"
                                 : "Queue it; with Shift, send now");

    auto *text = new styled::Edit(true);
    text->setFont(sheetFont());
    text->document()->setDefaultFont(sheetFont());
    text->setTabChangesFocus(!tabs_);
    text->setPlainText(whole.isEmpty()
                           ? "To: " + to + "\nFrom: " + fromLine() +
                                 "\nSubject: " + subject + "\nCc: " + cc +
                                 "\nBcc: \nAttached: \n\n" + content
                           : whole);
    // A draft, stationery or a message sent again with styles: its body
    // from its HTML.
    if (!body_html.isEmpty()) {
      const QTextBlock start = styled::bodyStart(text->document(), true);
      QTextCursor body(text->document());
      body.movePosition(QTextCursor::End);
      if (start.isValid()) body.setPosition(start.position(), QTextCursor::KeepAnchor);
      styled::insertHtml(body, body_html, true);
    }
    // A reply to a styled message, or its forwarding: the original as an
    // excerpt, with its bar, as in Eudora.
    if (!excerpt.isEmpty()) {
      QTextCursor end(text->document());
      end.movePosition(QTextCursor::End);
      end.insertBlock(QTextBlockFormat(), QTextCharFormat());
      styled::insertHtml(end, excerpt, false, 1);
      end.insertBlock(QTextBlockFormat(), QTextCharFormat());
      styled::setDepth(end, 0);
    }
    // Options > Composing Mail: the signature on the sheet from the start.
    if (show_sig_ && whole.isEmpty() && kind != 3)
      appendSignature(text->document(), signature->currentText(),
                      styled::isStyled(text->document(), true, sheetFont()), "");
    text->document()->clearUndoRedoStacks();
    QTextCursor cursor = text->textCursor();
    cursor.setPosition(4 + to.size());
    text->setTextCursor(cursor);
    if (fmt_bar_ && kind != 3) outer->addWidget(styled::formatBar(text, &window_));
    outer->addWidget(text);

    QMdiSubWindow *sub =
        child(page, subject.isEmpty() ? "No Recipient, No Subject" : subject,
              text);
    sub->resize(windowSize());
    addCompletion(text);
    new SpellHighlighter(text->document());
    composers_[sub] = Composer{kind, origin_folder, origin_id, draft,
                               text, encrypt, sign, signature, priority_box, encoding};
    QObject::connect(sub, &QObject::destroyed, &window_,
                     [this, sub] { composers_.remove(sub); });
    QObject::connect(queue, &QToolButton::clicked, &window_, [this] {
      const bool shift =
          QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
      submit(true, immediate_ != shift);
    });
    QObject::connect(save, &QToolButton::clicked, &window_,
                     [this] { submit(false); });
  }

  QMainWindow window_;
  QMdiArea mdi_;
  wazoo::Host wazoo_{window_, mdi_};
  struct OpenMessage {
    int folder;
    int id;
    QPlainTextEdit *text;
    QHBoxLayout *bar;  // its command bar, for a button the signature's check brings
    QPointer<HtmlView> html = nullptr;  // its HTML view, when it has one
  };

  // The text chosen in an open message, in its text view or its HTML view.
  static QString chosenIn(const OpenMessage &open) {
    const QString picked = open.text->textCursor().selectedText();
    if (!picked.isEmpty() || !open.html) return picked;
    return open.html->selectedText();
  }

  Callbacks cb_;
  QHash<QMdiSubWindow *, OpenMessage> messages_;
  QHash<QMdiSubWindow *, Composer> composers_;
  QList<Report> report_;
  bool filing_on_ = true;               // Tools > Filters > Active
  QTimer *filing_timer_ = nullptr;
  QTimer *relearn_timer_ = nullptr;
  QTimer *reorg_timer_ = nullptr;        // the reorganization's steps
  QString reorg_waiting_, reorg_making_;
  int reorg_runs_ = 0, reorg_moved_ = 0;
  qint64 reorg_retry_at_ = 0;
  bool reorg_planning_ = false, reorg_unlock_asked_ = false;
  QMap<int, QString> reorg_names_, reorg_targets_;  // group, its mailbox's name
  QList<ReorgMove> reorg_moves_;
  QByteArray filing_queue_;             // the next request, while one runs
  bool filing_asked_ = false, filing_queue_asked_ = false;
  int filing_moved_ = 0, filing_left_ = 0;
  QList<QPair<int, int>> filing_new_;   // arrivals of this check, to be filed
  struct Batch {
    int who;
    QByteArray items;
  };
  struct Task {
    int id;
    QString subject, to, state;
  };
  struct TaskError {
    QDateTime when;
    QString task, about, what;
  };
  struct Alive {
    std::mutex mutex;
    bool open = true;
  };
  QList<Account> accounts_;
  QList<Account> books_;
  Account trying_book_;
  bool trying_book_ok_ = false;
  struct Arrival {
    QString persona;
    QByteArray file;  // without its flags
    bool seen;        // read on the server already
  };
  QList<Arrival> arrived_;
  QHash<int, qint64> last_check_;
  bool offline_ = false;
  bool immediate_ = false;
  bool send_on_check_ = false, auto_images_ = false;
  bool show_toolbar_ = true, show_status_ = true, large_buttons_ = true;
  bool notify_ = true, alert_ = false, open_new_ = false, filter_report_ = true;
  bool task_front_ = true;
  QString boss_list_, boss_outside_, boss_inside_;  // Options > BossWatch
  bool boss_warn_outside_ = false, boss_warn_inside_ = false, boss_reply_all_ = false;
  int boss_many_ = 0;
  int mood_warn_ = 2;  // Options > MoodWatch: ask from this level, 0 never
  bool concentrate_ = false;  // Options > Viewing Mail: Content Concentrator
  bool warn_unread_ = true, warn_queued_ = true, warn_trash_ = true,
       warn_subject_ = true, warn_quit_ = true;
  QString message_font_;
  QToolBar *main_bar_ = nullptr;
  QList<QPair<QAction *, int>> tool_actions_;
  QAction *send_now_action_ = nullptr, *queue_action_ = nullptr;
  QList<QAction *> label_actions_;
  CloseGuard *close_guard_ = nullptr;
  bool wrap_ = true, keep_copies_ = true, use_qp_ = true, tabs_ = true,
       show_sig_ = false;
  // Options > Styled Text; send: 0 plain and styled, 1 styled, 2 plain.
  bool fmt_bar_ = true, styled_ask_ = false, sig_styles_ = true;
  int styled_send_ = 0;
  QString default_stationery_, default_sig_ = "Standard";
  bool ctrl_r_all_ = false, copy_priority_ = false, fcc_ = false, reply_sig_ = true,
       quote_selected_ = false, multi_reply_ = false, include_self_ = false,
       to_into_cc_ = false;
  int win_width_ = 80, win_height_ = 20, preview_secs_ = 2;
  bool preview_ = false, open_next_ = false, zoom_ = false;
  bool trash_read_ = true;  // Options > Viewing Mail: moved to Trash is read
  bool column_shown_[Columns] = {true, true, true, true, true, true,
                                 true, true, true, true};
  bool grid_ = false, count_selected_ = false, close_with_box_ = false,
       fumlub_ = false, drag_transfer_ = true, drag_select_ = true,
       show_unsubscribed_ = true;
  QAction *reply_action_ = nullptr, *reply_all_action_ = nullptr;
  bool uuencode_ = false, text_in_body_ = false, delete_saved_ = false;
  QString attach_dir_;
  bool complete_history_ = true, complete_book_ = true, list_only_ = false,
       complete_dropdown_ = true, complete_alpha_ = false, complete_replied_ = true;
  int complete_delay_ = 300, history_max_ = 200;
  bool smime_ = false, encrypt_default_ = false, sign_default_ = false,
       encrypt_self_ = true;
  QString signer_;  // a fingerprint, or empty for the key of one's address
  QString keyserver_;  // hkps://..., or empty for WKD and gpg's own choice
  qint64 grace_ = 0;
  QLabel *offline_label_ = nullptr;
  QAction *offline_action_ = nullptr;
  QSet<int> send_ids_;
  uint notice_id_ = 0;
  QTimer *auto_check_ = nullptr;
  bool server_op_ = false;
  int send_who_ = -1;
  bool send_any_ = false;
  struct RemoteContact {
    QString book, resource, name, address;
  };
  QList<RemoteContact> remote_;
  QTimer *book_timer_ = nullptr;
  QTimer *import_timer_ = nullptr;
  QSet<QString> looking_up_;  // addresses whose key is being looked up online
  bool junk_on_ = false, junk_book_ = true, junk_add_ = false;
  int junk_cutoff_ = 99;  // a spamicity of 0.99 and more is junk
  int import_count_ = 0, import_skipped_ = 0, import_problems_ = 0;
  QList<int> send_only_;
  QString as_from_;
  QList<Batch> batches_;
  QTreeWidget *mail_tree_ = nullptr;
  QListWidget *sig_list_ = nullptr;   // the Signatures window
  QListWidget *stat_list_ = nullptr;  // the Stationery window
  QTextCharFormat painter_;           // Format Painter's styles
  QPrinter printer_;                  // Print Setup's, for Print and Print One
  QFileSystemModel *files_model_ = nullptr;  // the File Browser
  struct TextFile {
    QPlainTextEdit *edit;
    QString path;  // empty: not saved yet
  };
  QHash<QMdiSubWindow *, TextFile> text_files_;
  QList<Link> links_;  // Link History, newest first
  QTableWidget *links_table_ = nullptr;
  bool painting_ = false;
  QMenu *mailbox_menu_ = nullptr, *transfer_menu_ = nullptr;
  QAction *menu_in_ = nullptr;           // Mailbox > In
  QHash<int, QAction *> menu_boxes_;     // the Mailbox menu's other lines
  QHash<int, int> unread_;               // unread counts, until a change
  QString not_stored_;                   // why storeAccount kept nothing
  QTimer *marks_timer_ = nullptr;
  QTreeWidget *people_list_ = nullptr;
  bool account_ready_ = false, unlocking_ = false;
  std::shared_ptr<Alive> alive_ = std::make_shared<Alive>();
  bool taking_spool_ = false;  // the local spool is being taken, in its thread
  QSet<QByteArray> checking_;  // messages whose signature is being checked
  QSet<QMdiSubWindow *> unlocked_;  // composers whose signing key was just unlocked
  bool unlocking_signer_ = false;
  bool generating_ = false;          // PGP > Generate Key Pair, in its thread
  QSet<QByteArray> decrypting_;      // messages being decrypted, in their threads
  QList<Task> tasks_;
  QList<TaskError> task_errors_;  // Eudora's Task Errors, newest last
  QTableWidget *errors_table_ = nullptr;
  int send_folder_ = -1;
  QTimer *send_timer_ = nullptr;
  QTimer *check_timer_ = nullptr;
  int check_new_ = 0, check_errors_ = 0;
  int check_runs_ = 0;      // checks and server operations begun
  QList<int> check_rows_;   // the personalities the last check took
  QTableWidget *tasks_table_ = nullptr;
  QMdiSubWindow *find_sub_ = nullptr;
  QTableWidget *find_table_ = nullptr;
  QTimer *find_timer_ = nullptr;
  QLabel *find_status_ = nullptr;
  QComboBox *find_field1_ = nullptr, *find_match1_ = nullptr;
  QComboBox *find_join_ = nullptr, *find_field2_ = nullptr;
  QComboBox *find_match2_ = nullptr, *find_scope_ = nullptr;
  QLineEdit *find_needle1_ = nullptr, *find_needle2_ = nullptr;
  QElapsedTimer find_clock_;
  QString last_find_;
  bool find_limited_ = false, find_rebuilding_ = false;
  QTableWidget *report_table_ = nullptr;
  QList<Contact> contacts_;
  int left_group_ = -1, mdi_group_ = -1, bottom_group_ = -1;  // Eudora's first groups
  bool book_loaded_ = false;  // read the first time the Address Book shows
  bool tasks_sized_ = false;  // Task Status was given Eudora's height
  QTableWidget *book_table_ = nullptr;
  QMdiSubWindow *keys_sub_ = nullptr;
  QTableWidget *keys_table_ = nullptr;
  std::map<int, View> views_;
  View *view_ = nullptr;
};

long long since_start_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now() - process_start)
      .count();
}

}  // namespace

// One client at a time: two would share the mailboxes and the server queue.
// The lock goes with the process, so a crash leaves none behind.
extern "C" int gd_single_instance(void) {
  const QByteArray path = qgetenv("HOME") + "/.local/state/Hyades/lock";
  const int fd = ::open(path.constData(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (fd < 0) return 1;  // no lock file to be had: better open than refuse
  if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return 1;  // fd stays open for life
  ::close(fd);
  return 0;
}

extern "C" void gd_already_open(void) {
  static int argc = 1;
  static char name[] = "hyades";
  static char *argv[] = {name, nullptr};
  QApplication application(argc, argv);
  QMessageBox::information(nullptr, "Hyades", "Hyades is already open.");
}

extern "C" int gd_run(gd_folder_fn folder, gd_open_fn open, gd_cell_fn cell,
                      gd_body_fn body, gd_sort_fn sort, gd_read_fn mark_read,
                      gd_id_of_fn id_of, gd_row_of_fn row_of, gd_move_fn move,
                      gd_commit_fn commit, gd_empty_fn empty, gd_log_fn log,
                      gd_set_fn priority, gd_set_fn label, gd_text_fn decrypt,
                      gd_text_fn sender, gd_text_fn key_of,
                      gd_header_fn header, gd_text_fn plain, gd_text_fn sheet,
                      gd_compose_fn compose,
                      gd_last_id_fn last_id, gd_find_start_fn find_start,
                      gd_find_poll_fn find_poll, gd_find_cancel_fn find_cancel,
                      gd_id_named_fn id_named, gd_claim_fn claim,
                      gd_send_done_fn send_done, gd_send_start_fn send_start,
                      gd_find_poll_fn send_poll, gd_find_start_fn imap_start,
                      gd_find_poll_fn imap_poll, gd_absorb_fn absorb,
           gd_rescan_fn rescan, gd_shown_at_fn shown_at,
           gd_can_hold_fn can_hold, gd_make_folder_fn make_folder,
           gd_can_hold_fn can_change, gd_make_folder_fn change_folder,
           gd_can_hold_fn forget, gd_can_hold_fn has_box,
           gd_can_hold_fn role_of, gd_place_fn place,
           gd_find_start_fn imap_create, gd_find_start_fn book_start,
           gd_find_poll_fn book_poll, gd_place_fn book_list,
           gd_queue_sent_fn queue_sent, gd_text_fn html, gd_text_fn images,
           gd_text_fn attachments, gd_text_fn path, gd_can_hold_fn unread,
                      gd_set_fn status, gd_set_fn send_at, gd_place_fn due,
                      gd_row_of_fn purge, gd_trash_fn set_trash,
                      gd_set_fn star) {
  log_line = log;
  try {
    qInstallMessageHandler(qtMessage);
    static int argc = 1;
    static char name[] = "hyades";
    static char *argv[] = {name, nullptr};
    const QByteArray traces = qgetenv("HOME") +
                              "/.local/state/Hyades/exceptions.log";
    const int traces_fd = ::open(traces.constData(),
                                 O_CREAT | O_WRONLY | O_APPEND, 0600);
    if (traces_fd >= 0) ::dup2(traces_fd, 2);
    Application application(argc, argv);
    // GNOME finds the dock's icon through the .desktop file of this name.
    QGuiApplication::setDesktopFileName("hyades");
    QApplication::setWindowIcon(QIcon(iconPath("hyades.png")));
    restoreTheme();

    const IconSet icon_set;
    icons = &icon_set;
    folder_source = folder;
    shown_source = shown_at;
    loadFolders();

    Interface interface(
        Callbacks{open, cell, body, sort, mark_read, id_of, row_of, move,
                  commit, empty, priority, label, decrypt, sender, key_of,
                  header, plain, sheet, compose, last_id, find_start,
                  find_poll, find_cancel, id_named, claim, send_done,
                  send_start, send_poll, imap_start, imap_poll, absorb,
                  rescan, can_hold, make_folder, can_change, change_folder, forget,
                  has_box, role_of, place, imap_create, book_start, book_poll, book_list, queue_sent, html, images, attachments, path,
                  unread, status, send_at, due, purge, set_trash, star});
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
