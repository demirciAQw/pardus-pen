/*
 * Glue between the drawing widgets and the lesson recorder.
 * Everything here runs on the UI thread and must stay cheap.
 */
#include <QApplication>
#include <QScreen>
#include <QTimer>
#include <QSocketNotifier>
#include <QMainWindow>

#include <constants.h>
#include <widgets/DrawingWidget.h>
#include <widgets/WhiteBoard.h>
#include <utils/Settings.h>
#include <utils/Recorder.h>
#include <utils/RecorderHooks.h>
#include <utils/misc.h>

#include <csignal>
#include <unistd.h>
#include <fcntl.h>

extern void clearCache();

static QTimer *screenTimer = nullptr;
static bool screenDirty = false;
static qint64 lastScreenShot = 0;
static bool screenEnabled = true;
static QMap<int, QString> bgSignature;
int boardGeneration = 0;

static int sigPipe[2] = {-1, -1};

static void onSignal(int sig) {
    char c = (char)sig;
    if (sigPipe[1] >= 0) {
        ssize_t r = write(sigPipe[1], &c, 1);
        (void)r;
    }
}

QString recorderRoot() {
    QString root = get_string("record-dir").trimmed();
    if (root.startsWith(QStringLiteral("~/"))) root = QDir::homePath() + root.mid(1);
    if (root.isEmpty()) root = rec::defaultRoot();
    QByteArray env = qgetenv("PARDUS_PEN_RECORD_DIR");
    if (!env.isEmpty()) root = QString::fromLocal8Bit(env);
    return root;
}

static void takeScreenSnapshot() {
    Recorder *r = Recorder::get();
    if (!r || !screenDirty || is_wayland || !board || board->getType() != TRANSPARENT) return;
    QWidget *win = mainWidget ? mainWidget->window() : nullptr;
    if (!win || !win->isVisible() || win->isMinimized()) return;
    qint64 now = rec::nowMs();
    if (now - lastScreenShot < 10000) {
        screenTimer->start(int(10000 - (now - lastScreenShot)) + 50);
        return;
    }
    QScreen *screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    QPixmap pix = screen->grabWindow(0);
    if (pix.isNull()) {
        screenEnabled = false; // not supported here, do not try again
        return;
    }
    lastScreenShot = now;
    screenDirty = false;
    r->captureScreen(pix.toImage(), drawing->getPageNum());
}

void recorderInit() {
    if (!get_bool("record") || qEnvironmentVariableIsSet("PARDUS_PEN_NO_RECORD")) {
        return;
    }
    Recorder::Config cfg;
    cfg.root = recorderRoot();
    int v = get_int("record-keep-days");
    cfg.keepDays = v > 0 ? v : 0;
    v = get_int("record-min-free-mb");
    cfg.minFreeMb = v > 0 ? v : 1024;
    v = get_int("record-idle-minutes");
    cfg.idleSplitMin = v > 0 ? v : 25;
    screenEnabled = get_bool("record-screen");
    Recorder::init(cfg);

    screenTimer = new QTimer();
    screenTimer->setSingleShot(true);
    screenTimer->setInterval(3000);
    QObject::connect(screenTimer, &QTimer::timeout, takeScreenSnapshot);

    // Logout, shutdown and `kill` must not lose the last changes.
    if (pipe(sigPipe) == 0) {
        fcntl(sigPipe[0], F_SETFD, FD_CLOEXEC);
        fcntl(sigPipe[1], F_SETFD, FD_CLOEXEC);
        fcntl(sigPipe[1], F_SETFL, O_NONBLOCK);
        QSocketNotifier *sn = new QSocketNotifier(sigPipe[0], QSocketNotifier::Read);
        QObject::connect(sn, &QSocketNotifier::activated, [=]() {
            char c;
            ssize_t r = read(sigPipe[0], &c, 1);
            (void)r;
            recorderShutdown();
            clearCache();
            enable_erc();
            _exit(0);
        });
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = onSignal;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, nullptr);
        sigaction(SIGHUP, &sa, nullptr);
        sigaction(SIGINT, &sa, nullptr);
    }
    atexit(recorderShutdown);
}

void recorderShutdown() {
    Recorder::shutdown();
}

static void checkBackground(Recorder *r, int page) {
    int type = board->getType();
    int ov = board->getOverlayType();
    QString sig = QStringLiteral("%1/%2/%3/%4/%5")
                      .arg(type).arg(ov)
                      .arg(board->ratios.value(page)).arg(board->rotates.value(page))
                      .arg(boardGeneration);
    if (bgSignature.value(page) == sig) return;
    bgSignature[page] = sig;
    QImage img;
    if (ov != BLANK) {
        // grid, music paper, picture or pdf page behind the ink
        img = board->grab().toImage();
    }
    r->captureBackground(img, page, type, ov);
}

void recorderCapture(const QImage &ink, const char *kind) {
    Recorder *r = Recorder::get();
    if (!r || !board || !drawing) return;
    int page = drawing->getPageNum();
    checkBackground(r, page);
    r->capture(ink, page, QString::fromLatin1(kind), board->getType(), board->getOverlayType());
    if (screenEnabled && !is_wayland && board->getType() == TRANSPARENT) {
        screenDirty = true;
        screenTimer->start();
    }
}

void recorderCapture(const QPixmap &ink, const char *kind) {
    if (!Recorder::get()) return;
    recorderCapture(ink.toImage(), kind);
}

const char *recorderKindForPen(int penType, int penStyle) {
    switch (penType) {
    case ERASER:
        return "erase";
    case SELECTION:
        return "select";
    case PENTEXT:
        return "text";
    default:
        break;
    }
    if (penStyle != SPLINE) return "shape";
    return "stroke";
}
