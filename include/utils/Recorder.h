#ifndef RECORDER_H
#define RECORDER_H

/*
 * Pardus Kalem otomatik ders kaydi (automatic lesson recorder)
 *
 * Every committed change on the board (pen stroke, eraser stroke, shape,
 * text, undo/redo, clear, page switch) is handed to Recorder::capture().
 * The UI thread only hands over an implicitly shared QImage. A low priority
 * worker thread compares it with the previous state of the same page,
 * writes only the changed rectangle as PNG (plus a full keyframe from time
 * to time) and appends one JSON line to events.jsonl.
 *
 * Disk layout:
 *   <root>/<yyyy-MM-dd>/<HH-mm-ss>/session.json   session info
 *   <root>/<yyyy-MM-dd>/<HH-mm-ss>/events.jsonl   one line per change
 *   <root>/<yyyy-MM-dd>/<HH-mm-ss>/frames/        keyframes, diffs, screens
 *   <root>/<yyyy-MM-dd>/<HH-mm-ss>/label.json     lesson name, manual pages
 *   <root>/ders-programi.txt                      optional timetable
 *
 * SessionReader rebuilds the board for any moment, NotebookDetector finds
 * the "notebook pages": the state of the board right before a significant
 * part of it was erased, plus the final state of every page.
 *
 * This file has no dependency on the drawing widgets so it can be tested
 * and used by the recordings viewer on its own.
 */

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QList>
#include <QMap>
#include <QSet>
#include <QFile>
#include <QRect>
#include <QSize>
#include <QColor>
#include <QDateTime>

namespace rec {

// page types, same values as constants.h
enum { PAGE_TRANSPARENT = 30, PAGE_WHITE = 31, PAGE_BLACK = 32 };
enum { OVERLAY_BLANK = 40 };

qint64 nowMs();
QString defaultRoot();
bool isInk(quint32 argbPremultiplied);
qint64 countInk(const QImage &img);

struct LessonTime {
    int start = 0; // minutes since midnight
    int end = 0;
};

// Timetable from <root>/ders-programi.txt
struct Timetable {
    QList<LessonTime> times;
    QMap<int, QStringList> lessons; // day of week (1 = Monday) -> names
    bool load(const QString &path);
    // index of the slot containing the given time, -1 if none
    int slotAt(const QDateTime &time) const;
    // nearest slot (for sessions started a bit early), -1 if no slots
    int nearestSlot(const QDateTime &time, int toleranceMin) const;
    QString lessonAt(const QDateTime &time) const;
    QStringList allLessons() const;
    static QString templateText();
};

QString timetablePath(const QString &root);
QString formatDuration(qint64 ms);
QString kindName(const QString &kind);
// human readable reason of a notebook page
QString markName(const QString &why);
QString dayName(const QDate &date);

} // namespace rec

struct RecEvent {
    qint64 seq = 0;
    qint64 t = 0;
    int page = 0;
    QString kind;
    bool key = false;     // file is a full keyframe
    QRect rect;           // changed rect (diff) or full rect (keyframe)
    QSize full;           // board size
    qint64 ink = 0;       // ink pixel count of the page after the event
    qint64 added = 0;     // pixels that became ink
    qint64 removed = 0;   // pixels that stopped being ink
    int bg = rec::PAGE_WHITE;
    int ov = rec::OVERLAY_BLANK;
    QString file;         // relative to session dir, empty if no change
    // times of earlier strokes merged into this event when the board was
    // too busy to store them one by one (the content is never lost)
    QList<qint64> merged;

    bool isInkEvent() const;
};

struct NotebookMark {
    int index = -1;      // index into SessionReader::events (state after it)
    qint64 seq = -1;
    int page = 0;
    qint64 t = 0;        // time of the captured state
    qint64 t0 = 0;       // first change belonging to this notebook page
    QString why;         // erase, clear, undo, end, manual
    qint64 lost = 0;     // erased pixels that triggered the mark
};

class NotebookDetector {
public:
    void feed(int index, const RecEvent &ev);
    QList<NotebookMark> finish();

    // thresholds in pixels, tuned for 1920x1080 and scaled by board area
    qint64 minInk = 2000;      // ignore nearly empty boards
    qint64 eraseAbs = 3000;    // erase run that removes this much is a "page"
    double eraseRel = 0.06;    // or this ratio of the board's ink
    qint64 addMin = 1500;      // new ink required since the previous mark
    void scaleFor(const QSize &board);

private:
    struct PageState {
        int prevIndex = -1;
        qint64 prevSeq = -1;
        qint64 prevInk = 0;
        qint64 prevT = 0;
        qint64 firstT = -1;       // first change after last mark
        qint64 added = 0;         // added since last mark
        bool hasMark = false;
        // current erase run
        bool inRun = false;
        int runIndex = -1;
        qint64 runSeq = -1;
        qint64 runInk = 0;
        qint64 runT = 0;
        qint64 runAdded = 0;      // "added" at run start
        qint64 runErased = 0;
        QString runKind;
        qint64 smallErased = 0;   // small corrections since last mark
    };
    QMap<int, PageState> st;
    QList<NotebookMark> marks;
    void closeRun(PageState &ps, int page);
    void emitMark(PageState &ps, int page, int index, qint64 seq, qint64 t,
                  qint64 addedAtState, const QString &why, qint64 lost);
};

struct SessionInfo {
    QString dir;
    qint64 start = 0;
    qint64 end = 0;
    int events = 0;
    int slot = -1;
    QString lesson;       // manual label or timetable lesson
    bool manualLesson = false;
    QString note;
    QString host;
    QString user;
};

class SessionReader {
public:
    bool open(const QString &dir);
    QString dir;
    SessionInfo info;
    QList<RecEvent> events;           // ink events (stroke, erase, ...)
    QList<RecEvent> screens;          // desktop snapshots (transparent mode)
    QList<RecEvent> backgrounds;      // board background images
    QSet<qint64> manual;              // user added pages (seq)
    QSet<qint64> hidden;              // user removed pages (seq)
    qint64 start = 0;
    qint64 end = 0;

    // Ink layer of events[index].page right after events[index].
    QImage inkAt(int index);
    // Ink composed on the page background as seen on the board.
    QImage boardAt(int index);
    // Image for a notebook page: desktop snapshot in transparent mode when
    // it shows exactly this state, the board otherwise.
    QImage pageImage(const NotebookMark &mark, bool *fromScreen = nullptr);
    // detected + manual - hidden marks
    QList<NotebookMark> notebook();
    QList<NotebookMark> detected();
    int indexOfSeq(qint64 seq) const;

    bool saveLabel(const QString &lesson, const QString &note);
    bool saveMarks();

private:
    int cacheIndex = -1;
    int cachePage = -1;
    QImage cacheImage;
    QMap<QString, QImage> bgCache;
    QImage loadFrame(const QString &file) const;
    QImage backgroundFor(int index, const QImage &ink);
};

// lists sessions (newest first), reads labels and resolves lessons
QList<SessionInfo> listSessions(const QString &root, const rec::Timetable &tt);
SessionInfo readSessionInfo(const QString &dir, const rec::Timetable &tt);

// Notebook PDF export. Each entry is a session directory.
struct NotebookExportOptions {
    QString title;
    bool header = true;
    int dpi = 120;
};
bool exportNotebookPdf(const QStringList &sessionDirs, const QString &pdfPath,
                       const NotebookExportOptions &opt, QString *error = nullptr,
                       int *pageCount = nullptr);

class Recorder : public QThread {
public:
    struct Config {
        bool enabled = true;
        QString root;
        int keyEvery = 40;          // full keyframe every N changes of a page
        int idleSplitMin = 25;      // new session after this much inactivity
        int keepDays = 0;           // delete older sessions (0 = never)
        int minFreeMb = 1024;       // stop recording below this free space
        int maxPagesInRam = 8;
    };

    static void init(const Config &cfg);
    static void shutdown();
    static Recorder *get();

    // UI thread: cheap, never blocks on disk. t = 0 means now.
    void capture(const QImage &ink, int page, const QString &kind,
                 int pageType, int overlayType, qint64 t = 0);
    void captureBackground(const QImage &board, int page, int pageType, int overlayType);
    void captureScreen(const QImage &screen, int page);

    QString currentSessionDir();
    qint64 droppedItems() const { return dropped; }
    // for tests: wait until the queue is empty
    void flush();

protected:
    void run() override;

private:
    explicit Recorder(const Config &cfg);
    enum ItemType { INK, BACKGROUND, SCREEN };
    struct Item {
        ItemType type = INK;
        qint64 t = 0;
        int page = 0;
        QString kind;
        QImage img;
        int bg = rec::PAGE_WHITE;
        int ov = rec::OVERLAY_BLANK;
        QList<qint64> merged;
    };
    struct PageCache {
        QImage last;          // ARGB32 premultiplied
        bool loaded = false;  // false: evicted, reload from evictFile
        QString evictFile;    // absolute path of the evicted state
        QSize size;
        int sinceKey = 0;
        qint64 ink = 0;
        qint64 used = 0;
        bool inSession = false; // already has a keyframe in the session
        int bg = rec::PAGE_WHITE;
        int ov = rec::OVERLAY_BLANK;
        QImage bgImage;       // last board background (null: plain color)
        bool bgKnown = false;
        bool bgDirty = false; // must be written to the session
    };

    Config cfg;
    QMutex mtx;
    QWaitCondition cond;
    QWaitCondition idleCond;
    QList<Item> queue;
    bool stopping = false;
    bool busy = false;
    qint64 dropped = 0;
    QString sessionDirShared;

    // worker state
    QString dir;
    QFile journal;
    QMap<int, PageCache> pagesCache;
    qint64 seq = 0;
    qint64 sessionStart = 0;
    qint64 lastT = 0;
    qint64 lastSync = 0;
    bool dirty = false;
    QStringList unsynced;     // files written since the last sync
    int sessionSlot = -1;
    int sessionEvents = 0;
    QMap<int, int> slotCounts;
    QSize boardSize;
    rec::Timetable tt;
    bool lowDisk = false;
    qint64 lastDiskCheck = 0;
    qint64 useCounter = 0;
    QString evictDir;

    void process(Item &item);
    void processInk(Item &item);
    void processBackground(Item &item);
    void processScreen(Item &item);
    bool ensureSession(qint64 t);
    bool openSession(qint64 t);
    void closeSession();
    void writeSessionInfo(bool closed);
    void writeEvent(const RecEvent &ev);
    void writeBackground(int page, PageCache &pc, qint64 t);
    bool writeImage(const QImage &img, const QString &rel, const char *fmt, int quality);
    void syncIfNeeded(bool force);
    void cleanupOld();
    bool checkDisk(qint64 t);
    void touchPage(int page);
    void evictPages(int keep);
    PageCache &pageCache(int page);
    void log(const QString &msg);
};

#endif
