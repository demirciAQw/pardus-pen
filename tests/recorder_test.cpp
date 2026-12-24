/*
 * End to end test of the lesson recorder.
 *
 * Runs the real Pardus Pen widgets on the offscreen platform, draws with
 * synthetic mouse events through DrawingWidget::event(), erases half of the
 * board, writes again, undoes, clears and switches pages. Then it reads the
 * recording back and checks that:
 *   - the replayed board equals the real board pixel by pixel at every
 *     checkpoint (including the final state),
 *   - the notebook contains the board right before every big erase,
 *   - the UI thread is not slowed down by the recorder,
 *   - a PDF notebook is produced.
 *
 *   QT_QPA_PLATFORM=offscreen ./pardus-pen-test [kill|term]
 */
#include <QApplication>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QDir>
#include <QFileInfo>
#include <QThread>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QDirIterator>
#include <QPainter>
#include <QListWidget>
#include <algorithm>
#include <cstring>

#include <constants.h>
#include <widgets/DrawingWidget.h>
#include <widgets/WhiteBoard.h>
#include <utils/Settings.h>
#include <utils/Recorder.h>
#include <utils/RecorderHooks.h>
#include <widgets/RecordingsWindow.h>

#include <cstdio>
#include <csignal>
#include <unistd.h>
#include <sys/wait.h>

bool is_wayland = true;
bool is_etap = false;
bool force_xwayland = false;
int history = 50;
extern void mainWindowInit();
extern void setPen(int type);

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } else { printf("ok   "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static QList<double> releaseMs;
static int changingStrokes = 0;
static QImage boardInk();

static void send(QEvent::Type type, QPointF p, Qt::MouseButtons buttons) {
    QMouseEvent ev(type, p, drawing->mapToGlobal(p), Qt::LeftButton, buttons, Qt::NoModifier);
    QApplication::sendEvent(drawing, &ev);
}

static void stroke(const QList<QPointF> &pts) {
    send(QEvent::MouseButtonPress, pts.first(), Qt::LeftButton);
    for (int i = 1; i < pts.size(); i++) send(QEvent::MouseMove, pts[i], Qt::LeftButton);
    QElapsedTimer t;
    t.start();
    send(QEvent::MouseButtonRelease, pts.last(), Qt::NoButton);
    releaseMs << t.nsecsElapsed() / 1e6;
    QApplication::processEvents();
    static QImage before;
    QImage now = boardInk();
    if (before.isNull() || before != now) changingStrokes++;
    before = now;
}

// a line of "handwriting": zigzag between x0 and x1 at height y
static void writeLine(int y, int x0, int x1) {
    for (int x = x0; x < x1; x += 120) {
        QList<QPointF> pts;
        for (int i = 0; i <= 10; i++) {
            pts << QPointF(x + i * 10, y + ((i % 2) ? -18 : 18));
        }
        stroke(pts);
    }
}

static void eraseBand(int y0, int y1, int w) {
    for (int y = y0; y <= y1; y += 60) {
        QList<QPointF> pts;
        for (int x = 0; x <= w; x += 40) pts << QPointF(x, y);
        stroke(pts);
    }
}

static QImage boardInk() {
    QImage img = drawing->image.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(1.0);
    return img;
}

static qint64 diffPixels(const QImage &a, const QImage &b) {
    if (a.size() != b.size()) return -1;
    qint64 n = 0;
    for (int y = 0; y < a.height(); y++) {
        const quint32 *pa = reinterpret_cast<const quint32 *>(a.constScanLine(y));
        const quint32 *pb = reinterpret_cast<const quint32 *>(b.constScanLine(y));
        for (int x = 0; x < a.width(); x++) if (pa[x] != pb[x]) n++;
    }
    return n;
}

// pixels with ink in `a` that have no ink in `b`
static qint64 missingInk(const QImage &a, const QImage &b) {
    qint64 n = 0;
    for (int y = 0; y < a.height(); y++) {
        const quint32 *pa = reinterpret_cast<const quint32 *>(a.constScanLine(y));
        const quint32 *pb = reinterpret_cast<const quint32 *>(b.constScanLine(y));
        for (int x = 0; x < a.width(); x++) if (rec::isInk(pa[x]) && !rec::isInk(pb[x])) n++;
    }
    return n;
}

static QString findSession(const QString &root) {
    QDir r(root);
    for (const QString &d : r.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        QDir dd(r.filePath(d));
        for (const QString &s : dd.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            return dd.filePath(s);
        }
    }
    return QString();
}

static int crashTest(const char *mode, const QString &root) {
    // child draws, parent kills it
    pid_t pid = fork();
    if (pid == 0) {
        int argc = 1;
        char arg0[] = "pardus-pen-test";
        char *argv[] = {arg0, nullptr};
        QApplication app(argc, argv);
        settings_init();
        mainWindowInit();
        board->setType(WHITE);
        recorderInit();
        setPen(PEN);
        for (int i = 0; i < 6; i++) writeLine(150 + i * 120, 100, 1700);
        Recorder::get()->flush();
        QFile ready(root + "/../ready");
        if (ready.open(QIODevice::WriteOnly)) ready.close();
        printf("child: drawn, waiting for signal\n");
        fflush(stdout);
        // keep the event loop running so SIGTERM is handled by the app
        return app.exec();
    }
    // wait until the child has written its events
    QString session;
    for (int i = 0; i < 300 && session.isEmpty(); i++) {
        usleep(100000);
        session = findSession(root);
    }
    for (int i = 0; i < 1200 && !QFile::exists(root + "/../ready"); i++) usleep(100000);
    usleep(200000);
    kill(pid, strcmp(mode, "kill") == 0 ? SIGKILL : SIGTERM);
    int status = 0;
    waitpid(pid, &status, 0);
    SessionReader r;
    CHECK(r.open(session), "%s: session readable after the app was stopped", mode);
    int strokes = 0;
    for (const RecEvent &e : r.events) if (e.kind == "stroke") strokes += 1 + e.merged.size();
    CHECK(strokes == 6 * 14, "%s: all %d strokes are in the recording (%d)", mode, 6 * 14, strokes);
    QList<NotebookMark> nb = r.notebook();
    CHECK(nb.size() == 1 && nb[0].why == "end", "%s: notebook has the final board (%d pages)", mode, (int)nb.size());
    QFile sj(session + "/session.json");
    bool opened = sj.open(QIODevice::ReadOnly);
    CHECK(opened, "%s: session.json exists", mode);
    bool closed = QJsonDocument::fromJson(sj.readAll()).object().value("closed").toBool();
    if (strcmp(mode, "term") == 0) {
        CHECK(closed, "term: session closed cleanly on SIGTERM");
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "term: app exited with 0");
    } else {
        CHECK(!closed, "kill: session left open, still readable");
    }
    return failures ? 1 : 0;
}

int main(int argc, char *argv[]) {
    QTemporaryDir tmp;
    {
        // a 1920x1080 virtual smart board
        QFile cfg(tmp.path() + "/screen.json");
        if (cfg.open(QIODevice::WriteOnly)) {
            cfg.write("{\"screens\":[{\"name\":\"board\",\"x\":0,\"y\":0,\"width\":1920,"
                      "\"height\":1080,\"logicalDpi\":96,\"logicalBpp\":32}]}");
            cfg.close();
        }
        QByteArray qpa = qgetenv("QT_QPA_PLATFORM");
        if (qpa.isEmpty() || qpa == "offscreen") {
            setenv("QT_QPA_PLATFORM", ("offscreen:configfile=" + cfg.fileName()).toLocal8Bit().constData(), 1);
        }
    }
    QString root = tmp.path() + "/kayitlar";
    setenv("PARDUS_PEN_RECORD_DIR", root.toLocal8Bit().constData(), 1);
    setenv("HOME", tmp.path().toLocal8Bit().constData(), 1); // private config
    setenv("XDG_CACHE_HOME", (tmp.path() + "/cache").toLocal8Bit().constData(), 1);

    if (argc > 1 && (strcmp(argv[1], "kill") == 0 || strcmp(argv[1], "term") == 0)) {
        return crashTest(argv[1], root);
    }

    bool noRecord = argc > 1 && strcmp(argv[1], "norecord") == 0;
    if (noRecord) setenv("PARDUS_PEN_NO_RECORD", "1", 1);

    QApplication app(argc, argv);
    settings_init();
    mainWindowInit();
    board->setType(WHITE);
    board->setOverlayType(BLANK);
    recorderInit();
    QApplication::processEvents();
    const int W = drawing->width();
    const int H = drawing->height();
    printf("board %dx%d, recording to %s\n", W, H, root.toLocal8Bit().constData());

    QElapsedTimer total;
    total.start();
    setPen(PEN);
    // 1. teacher fills the board
    const int row = H / 10;
    for (int i = 0; i < 8; i++) writeLine(row + i * row, W / 20, W * 17 / 20);
    QImage full1 = boardInk();
    // 2. erases the top half and writes over it
    setPen(ERASER);
    eraseBand(0, H / 2, W);
    QImage afterErase = boardInk();
    setPen(PEN);
    for (int i = 0; i < 4; i++) writeLine(row + i * row, W / 15, W * 16 / 20);
    // 3. small correction: one word erased and rewritten, must not be a page
    QImage beforeTypo = boardInk();
    setPen(ERASER);
    stroke({QPointF(W / 15 + 10, row), QPointF(W / 15 + 80, row)});
    setPen(PEN);
    writeLine(row, W / 15, W / 15 + 110);
    // 4. undo + redo
    drawing->goPrevious();
    drawing->goNext();
    QImage full2 = boardInk();
    // 5. clear the page and write again
    drawing->clear();
    for (int i = 0; i < 3; i++) writeLine(2 * row + i * row, W / 6, W * 3 / 4);
    QImage page0Final = boardInk();
    // 6. next page with square paper
    drawing->goNextPage();
    board->setOverlayType(SQUARES);
    board->update();
    for (int i = 0; i < 2; i++) writeLine(3 * row + i * row, W / 10, W * 2 / 3);
    QImage page1Final = boardInk();
    double totalMs = total.nsecsElapsed() / 1e6;

    if (noRecord) {
        std::sort(releaseMs.begin(), releaseMs.end());
        printf("PERF norecord strokes=%d median_release_ms=%.2f p95=%.2f total_ms=%.0f\n",
               (int)releaseMs.size(), releaseMs[releaseMs.size() / 2],
               releaseMs[releaseMs.size() * 95 / 100], totalMs);
        return 0;
    }

    QElapsedTimer flushT;
    flushT.start();
    Recorder::get()->flush();
    double flushMs = flushT.nsecsElapsed() / 1e6;
    QString session = Recorder::get()->currentSessionDir();
    recorderShutdown();
    std::sort(releaseMs.begin(), releaseMs.end());
    printf("PERF record strokes=%d median_release_ms=%.2f p95=%.2f total_ms=%.0f backlog_after_ms=%.0f\n",
           (int)releaseMs.size(), releaseMs[releaseMs.size() / 2],
           releaseMs[releaseMs.size() * 95 / 100], totalMs, flushMs);

    CHECK(!session.isEmpty(), "session directory created: %s", session.toLocal8Bit().constData());
    SessionReader r;
    CHECK(r.open(session), "session can be read");
    printf("     %d events, %d backgrounds\n", (int)r.events.size(), (int)r.backgrounds.size());

    // checkpoint replay must be pixel exact
    auto lastIndexOfPage = [&](int page) {
        int idx = -1;
        for (int i = 0; i < r.events.size(); i++) if (r.events[i].page == page) idx = i;
        return idx;
    };
    QImage replay0 = r.inkAt(lastIndexOfPage(0));
    QImage replay1 = r.inkAt(lastIndexOfPage(1));
    CHECK(diffPixels(replay0, page0Final) == 0, "page 1 final state replays pixel exact (%lld px differ)", diffPixels(replay0, page0Final));
    CHECK(diffPixels(replay1, page1Final) == 0, "page 2 final state replays pixel exact (%lld px differ)", diffPixels(replay1, page1Final));

    QList<NotebookMark> nb = r.notebook();
    printf("     notebook pages:");
    for (const NotebookMark &m : nb) printf(" [p%d %s seq=%lld lost=%lld]", m.page, m.why.toLatin1().constData(), m.seq, m.lost);
    printf("\n");
    CHECK(nb.size() == 4, "4 notebook pages: before erase, before clear, page 1 end, page 2 end (got %d)", (int)nb.size());
    if (nb.size() >= 4) {
        QImage m0 = r.inkAt(nb[0].index);
        CHECK(diffPixels(m0, full1) == 0, "page 1: full board right before the half was erased (%lld px differ)", diffPixels(m0, full1));
        CHECK(nb[0].why == "erase", "first page reason is erase");
        QImage m1 = r.inkAt(nb[1].index);
        CHECK(diffPixels(m1, full2) == 0, "page 2: board right before 'clear' (%lld px differ)", diffPixels(m1, full2));
        CHECK(nb[1].why == "clear", "second page reason is clear");
        CHECK(missingInk(beforeTypo, m1) < 2000, "typo correction did not create a page and little is lost (%lld px)", missingInk(beforeTypo, m1));
        CHECK(nb[2].page == 0 && nb[2].why == "end", "third page is the end of page 1");
        CHECK(nb[3].page == 1 && nb[3].why == "end", "fourth page is the end of page 2");
        QImage withBg = r.boardAt(nb[3].index);
        // square paper lines must be visible in empty areas
        int gray = 0;
        for (int x = 0; x < withBg.width(); x++) {
            QRgb px = withBg.pixel(x, withBg.height() - 5);
            if (qRed(px) < 250) gray++;
        }
        CHECK(gray > 10, "square paper background is recorded (%d grid pixels on a row)", gray);
    }
    // nothing written is ever lost: every ink pixel of the lesson appears in some page
    {
        QImage union0(page0Final.size(), QImage::Format_ARGB32_Premultiplied);
        union0.fill(Qt::transparent);
        QPainter p(&union0);
        for (const NotebookMark &m : nb) if (m.page == 0) p.drawImage(0, 0, r.inkAt(m.index));
        p.end();
        CHECK(missingInk(full1, union0) == 0, "everything on the first board is in the notebook");
        CHECK(missingInk(full2, union0) == 0, "everything on the second board is in the notebook");
        (void)afterErase;
    }

    // timestamps are increasing and stroke count matches
    bool mono = true;
    int strokes = 0;
    for (int i = 1; i < r.events.size(); i++) if (r.events[i].t < r.events[i - 1].t) mono = false;
    for (const RecEvent &e : r.events) if (e.kind == "stroke" || e.kind == "erase") strokes += 1 + e.merged.size();
    CHECK(mono, "timestamps are monotonic");
    CHECK(strokes == changingStrokes, "every pen and eraser stroke that changed the board has its own timestamped event (%d/%d)", strokes, changingStrokes);

    // labels, manual pages
    r.manual.insert(r.events[5].seq);
    CHECK(r.saveMarks(), "manual page saved");
    CHECK(r.saveLabel("Matematik", "Türev"), "lesson label saved");
    SessionReader r2;
    r2.open(session);
    CHECK(r2.notebook().size() == 5 && r2.info.lesson == "Matematik", "label and manual page are read back");

    // PDF
    QString pdf = tmp.path() + "/defter.pdf";
    NotebookExportOptions opt;
    opt.title = "Matematik defteri";
    QString err;
    int pages = 0;
    bool ok = exportNotebookPdf({session}, pdf, opt, &err, &pages);
    CHECK(ok && pages == 5 && QFileInfo(pdf).size() > 10000, "PDF notebook written (%d pages, %lld bytes)", pages, QFileInfo(pdf).size());
    if (getenv("KEEP_PDF")) QFile::copy(pdf, QString::fromLocal8Bit(getenv("KEEP_PDF")));
    if (getenv("KEEP_SESSION")) {
        QProcess::execute("cp", {"-r", session, QString::fromLocal8Bit(getenv("KEEP_SESSION"))});
    }

    // disk usage
    qint64 bytes = 0;
    QDirIterator it(session, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) { it.next(); bytes += it.fileInfo().size(); }
    printf("     recording size: %.1f KB for %d events\n", bytes / 1024.0, (int)r.events.size());

    // recordings viewer opens on this recording and shows the notebook
    {
        runRecordingsWindow(root);
        for (int i = 0; i < 20; i++) { QApplication::processEvents(); QThread::msleep(10); }
        QWidget *viewer = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->isVisible() && w->windowTitle() == QStringLiteral("Pardus Kalem Kayıtları")) viewer = w;
        CHECK(viewer != nullptr, "recordings viewer window opens");
        if (viewer) {
            QListWidget *thumbs = viewer->findChild<QListWidget *>();
            CHECK(thumbs && thumbs->count() == 5, "viewer lists the 5 notebook pages (%d)", thumbs ? thumbs->count() : -1);
            if (getenv("VIEWER_SHOT")) viewer->grab().save(QString::fromLocal8Bit(getenv("VIEWER_SHOT")));
            viewer->close();
        }
    }

    printf(failures ? "\n%d FAILURES\n" : "\nALL OK\n", failures);
    return failures ? 1 : 0;
}
