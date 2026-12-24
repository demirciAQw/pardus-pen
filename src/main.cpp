#include <QApplication>
#include <QWidget>
#include <QPushButton>
#include <QMainWindow>
#include <QColorDialog>
#include <QProcess>
#include <QTranslator>
#include <algorithm>

#include <stdlib.h>
#include <locale.h>
#include <libintl.h>

#include <constants.h>
#include <utils/Settings.h>
#include <utils/Archive.h>
#include <widgets/DrawingWidget.h>

#include <utils/eta-keyboard.h>
#include <utils/misc.h>
#include <utils/Recorder.h>
#include <utils/RecorderHooks.h>
#include <widgets/RecordingsWindow.h>


bool is_wayland;
bool is_etap = false;
extern void mainWindowInit();
bool force_xwayland = false;
int history;

#ifdef DBUS
static void accept_screenshot_permission(){
    const char* cmd = "dbus-send --session \
    --print-reply=literal \
    --dest=org.freedesktop.impl.portal.PermissionStore \
    /org/freedesktop/impl/portal/PermissionStore \
    org.freedesktop.impl.portal.PermissionStore.SetPermission \
    string:'screenshot' \
    boolean:'true' \
    string:'screenshot' \
    string:'tr.org.pardus.pen' \
    array:string:'yes'";
    int rc = system(cmd);
    if(rc > 0){
        printf("Failed to call dbus-send\n");
    }
}
#endif

static bool detect_etap(){
    FILE *f = fopen("/etc/os-release", "r");
    if(f == NULL){
        return false;
    }
    char buffer[1024];
    while (fgets(buffer, sizeof(buffer), f)) {
        char needed[] = "VERSION_CODENAME=";
        if(strncmp(needed, buffer, strlen(needed)) == 0){
            return (strncmp(buffer+strlen(needed), "etap", 4) == 0);
        }
    }
    fclose(f);
    return false;
}

// pardus-pen --defter-pdf CIKTI.pdf [--ders AD] [--baslangic yyyy-MM-dd]
//            [--bitis yyyy-MM-dd] [--oturum KLASOR]... [--kok KAYIT_KLASORU]
static int exportNotebookCli(const QStringList &args, const QString &root) {
    QString out, lesson;
    QDate from, to;
    QStringList dirs;
    for (int i = 1; i < args.size(); i++) {
        QString next = i + 1 < args.size() ? args[i + 1] : QString();
        if (args[i] == QStringLiteral("--defter-pdf")) { out = next; i++; }
        else if (args[i] == QStringLiteral("--ders")) { lesson = next; i++; }
        else if (args[i] == QStringLiteral("--baslangic")) { from = QDate::fromString(next, Qt::ISODate); i++; }
        else if (args[i] == QStringLiteral("--bitis")) { to = QDate::fromString(next, Qt::ISODate); i++; }
        else if (args[i] == QStringLiteral("--oturum")) { dirs << next; i++; }
        else if (args[i] == QStringLiteral("--kok")) { i++; }
    }
    if (out.isEmpty()) {
        fprintf(stderr, "Kullanım: pardus-pen --defter-pdf CIKTI.pdf [--ders AD] "
                        "[--baslangic yyyy-MM-dd] [--bitis yyyy-MM-dd] [--oturum KLASOR] [--kok KLASOR]\n");
        return 2;
    }
    if (dirs.isEmpty()) {
        rec::Timetable tt;
        tt.load(rec::timetablePath(root));
        QList<SessionInfo> all = listSessions(root, tt);
        std::reverse(all.begin(), all.end());
        for (const SessionInfo &s : all) {
            QDate d = QDateTime::fromMSecsSinceEpoch(s.start).date();
            if (from.isValid() && d < from) continue;
            if (to.isValid() && d > to) continue;
            if (!lesson.isEmpty() && s.lesson.compare(lesson, Qt::CaseInsensitive) != 0) continue;
            dirs << s.dir;
        }
    }
    NotebookExportOptions opt;
    if (!lesson.isEmpty()) opt.title = lesson + QStringLiteral(" defteri");
    QString err;
    int pages = 0;
    if (!exportNotebookPdf(dirs, out, opt, &err, &pages)) {
        fprintf(stderr, "%s\n", err.toLocal8Bit().constData());
        return 1;
    }
    printf("%d ders, %d sayfa: %s\n", (int)dirs.size(), pages, out.toLocal8Bit().constData());
    return 0;
}

int main(int argc, char *argv[]) {
    disable_erc();
    settings_init();
#ifdef ETAP19
    QStringList args1;
    QProcess p1;
    args1 << "-e" << "eta-disable-gestures@pardus.org.tr";
    p1.execute("gnome-shell-extension-tool", args1);

    QStringList args2;
    QProcess p2;
    args2 << "set" << "org.gnome.mutter" << "overlay-key" << "''";
    p2.execute("gsettings", args2);
#endif

    is_etap = detect_etap();
    is_wayland = (getenv("WAYLAND_DISPLAY") != NULL);
    // gnome wayland fullscreen compositor is buggy.
    // Force prefer Xwayland for fix this issue.
    if(getenv("XDG_CURRENT_DESKTOP")){
        force_xwayland = strncmp(getenv("XDG_CURRENT_DESKTOP"), "gnome", 5) == 0 || \
            strncmp(getenv("XDG_CURRENT_DESKTOP"), "GNOME", 5) == 0;
    }
    // Force use X11 or Xwayland
    if(get_bool("xwayland") || force_xwayland){
        setenv("QT_QPA_PLATFORM", "xcb;wayland",1);
        is_wayland = false;
    }
    //Force ignore system dpi
    setenv("QT_AUTO_SCREEN_SCALE_FACTOR", "0", 1);
    setenv("QT_ENABLE_HIGHDPI_SCALING", "0", 1);
    setenv("QT_SCREEN_SCALE_FACTORL", "1", 1);
    setenv("QT_SCALE_FACTOR", "1", 1);
    //unset qt style override, there's a bug with input when using qt6 build and kvantum
    setenv("QT_STYLE_OVERRIDE", "", 1);

    // history size
    history = get_int("history");
    if(history < 0){
        history = 50;
    }

    // translation part
    const char *systemLanguage = getenv("LANG");
    if (systemLanguage != nullptr) {
        bindtextdomain("pardus-pen", "/usr/share/locale");
        setlocale(LC_ALL, systemLanguage);
        textdomain("pardus-pen");
    } else {
        fprintf(stderr, "WARNING: LANG environment variable not set.\n");
    }

    #ifdef QT5
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    #endif
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QCoreApplication::setAttribute(Qt::AA_SynthesizeMouseForUnhandledTouchEvents, true);

    QCoreApplication::setApplicationName(_("Pardus Pen"));
    QCoreApplication::setOrganizationName("Pardus");

    QApplication app(argc, argv);

    QTranslator qtTranslator;
    #ifdef QT5
    (void)qtTranslator.load("qt_" + QLocale::system().name(),
        QLibraryInfo::location(QLibraryInfo::TranslationsPath));
    #else
    (void)qtTranslator.load("qt_" + QLocale::system().name(),
        QLibraryInfo::path(QLibraryInfo::TranslationsPath));
    #endif
    app.installTranslator(&qtTranslator);

    QString qpa = QGuiApplication::platformName();
    if(qpa != QString("xcb")){
        is_wayland = true;
    }

    // Recordings viewer and notebook export (no drawing window)
    {
        QStringList args = app.arguments();
        auto argValue = [&](const QString &name) -> QString {
            int i = args.indexOf(name);
            return (i >= 0 && i + 1 < args.size()) ? args[i + 1] : QString();
        };
        QString root = argValue(QStringLiteral("--kok"));
        if (root.isEmpty()) root = recorderRoot();
        if (args.contains(QStringLiteral("--kayitlar")) || args.contains(QStringLiteral("--recordings"))) {
            enable_erc();
            runRecordingsWindow(root);
            return app.exec();
        }
        if (args.contains(QStringLiteral("--defter-pdf"))) {
            enable_erc();
            return exportNotebookCli(args, root);
        }
    }

    mainWindowInit();
    recorderInit();

    #ifdef DBUS
    if(!get_bool("dbus_init")){
        accept_screenshot_permission();
        set_bool("dbus_init", true);
    }
    #endif

#ifdef LIBARCHIVE
    if (argc > 1 && argv[1][0] != '-') {
        openFile( QString(argv[1]));
    }
#endif
    return app.exec();
}


