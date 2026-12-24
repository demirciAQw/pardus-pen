/*
 * Timetable, lesson split and labelling test (no widgets needed).
 *   ./pardus-pen-timetable-test
 */
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <cstdio>

#include <utils/Recorder.h>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); } else { printf("ok   "); } printf(__VA_ARGS__); printf("\n"); } while (0)

static void scribble(QImage &img, int y) {
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::blue, 4));
    for (int x = 100; x < 1700; x += 40) p.drawLine(x, y - 20, x + 20, y + 20);
}

int main(int argc, char *argv[]) {
    setenv("QT_QPA_PLATFORM", "offscreen", 0);
    QGuiApplication app(argc, argv);
    QTemporaryDir tmp;
    QString root = tmp.path() + "/kayit";
    QDir().mkpath(root);
    setenv("XDG_CACHE_HOME", (tmp.path() + "/cache").toLocal8Bit().constData(), 1);

    // --- parsing ---
    {
        QFile f(rec::timetablePath(root));
        if (!f.open(QIODevice::WriteOnly)) return 2;
        f.write("# deneme\n"
                "saatler = 08:30-09:10, 09:20-10:00, 10:10-10:50\n"
                "Pazartesi = Matematik, Fizik, \n"
                "SALI = Türkçe,,Kimya\n"
                "çarşamba: Tarih\n");
    }
    rec::Timetable tt;
    CHECK(tt.load(rec::timetablePath(root)), "timetable file loads");
    CHECK(tt.times.size() == 3, "3 lesson times parsed (%d)", (int)tt.times.size());
    QDate monday(2026, 12, 21), tuesday(2026, 12, 22), wednesday(2026, 12, 23);
    auto at = [](QDate d, int h, int m) { return QDateTime(d, QTime(h, m)); };
    CHECK(tt.lessonAt(at(monday, 8, 45)) == "Matematik", "Monday 08:45 is Matematik");
    CHECK(tt.lessonAt(at(monday, 9, 30)) == "Fizik", "Monday 09:30 is Fizik");
    CHECK(tt.lessonAt(at(monday, 8, 25)) == "Matematik", "5 minutes before the bell counts as the lesson");
    CHECK(tt.lessonAt(at(monday, 10, 20)).isEmpty(), "empty slot has no lesson");
    CHECK(tt.lessonAt(at(tuesday, 10, 20)) == "Kimya", "Tuesday (uppercase SALI) slot 3 is Kimya");
    CHECK(tt.lessonAt(at(tuesday, 9, 30)).isEmpty(), "Tuesday empty slot between commas");
    CHECK(tt.lessonAt(at(wednesday, 8, 40)) == "Tarih", "Wednesday with ':' and Turkish letters");
    CHECK(tt.slotAt(at(monday, 9, 15)) == -1, "break time is not a slot");
    CHECK(tt.allLessons().size() == 5, "5 distinct lessons (%d)", (int)tt.allLessons().size());

    // --- recording across a bell ---
    Recorder::Config cfg;
    cfg.root = root;
    cfg.minFreeMb = 1;
    Recorder::init(cfg);
    Recorder *r = Recorder::get();
    QImage img(1920, 1080, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    auto ms = [&](int h, int m, int s) { return at(monday, h, 0).addSecs(m * 60 + s).toMSecsSinceEpoch(); };
    // Matematik 08:31..09:05
    for (int i = 0; i < 6; i++) {
        scribble(img, 100 + i * 100);
        r->capture(img.copy(), 0, "stroke", rec::PAGE_WHITE, rec::OVERLAY_BLANK, ms(8, 31 + i * 6, 0));
    }
    // break: teacher writes one more line at 09:12 (still Matematik session)
    scribble(img, 700);
    r->capture(img.copy(), 0, "stroke", rec::PAGE_WHITE, rec::OVERLAY_BLANK, ms(9, 12, 0));
    // Fizik 09:21: the previous board is still there, teacher continues below
    scribble(img, 800);
    r->capture(img.copy(), 0, "stroke", rec::PAGE_WHITE, rec::OVERLAY_BLANK, ms(9, 21, 0));
    scribble(img, 900);
    r->capture(img.copy(), 0, "stroke", rec::PAGE_WHITE, rec::OVERLAY_BLANK, ms(9, 25, 0));
    // after a long idle gap on the same slot -> separate session
    scribble(img, 1000);
    r->capture(img.copy(), 0, "stroke", rec::PAGE_WHITE, rec::OVERLAY_BLANK, ms(9, 25, 0) + 30 * 60000);
    r->flush();
    Recorder::shutdown();

    QList<SessionInfo> sessions = listSessions(root, tt);
    CHECK(sessions.size() == 3, "3 sessions: Matematik, Fizik, after idle (%d)", (int)sessions.size());
    if (sessions.size() == 3) {
        // newest first
        const SessionInfo &mat = sessions[2], &fiz = sessions[1];
        CHECK(mat.lesson == "Matematik", "first session labelled Matematik ('%s')", mat.lesson.toUtf8().constData());
        CHECK(fiz.lesson == "Fizik", "second session labelled Fizik ('%s')", fiz.lesson.toUtf8().constData());
        CHECK(mat.events == 7, "break time stroke stays in the Matematik session (%d events)", mat.events);
        SessionReader sr;
        sr.open(fiz.dir);
        CHECK(!sr.events.isEmpty() && sr.events.first().kind == "start", "Fizik session starts with the board left from Matematik");
        QList<NotebookMark> nb = sr.notebook();
        CHECK(nb.size() == 1, "Fizik notebook has 1 page (%d)", (int)nb.size());
        // manual label overrides the timetable
        sr.saveLabel("Fizik Lab", "");
        CHECK(readSessionInfo(fiz.dir, tt).lesson == "Fizik Lab", "manual label overrides the timetable");
        // per lesson notebook
        QString pdf = tmp.path() + "/mat.pdf";
        NotebookExportOptions opt;
        opt.title = "Matematik defteri";
        int pages = 0;
        QString err;
        CHECK(exportNotebookPdf({mat.dir}, pdf, opt, &err, &pages) && pages == 1, "Matematik PDF (%d pages) %s", pages, err.toUtf8().constData());
        // the Matematik notebook page must contain the break time line too
        SessionReader ms2;
        ms2.open(mat.dir);
        QList<NotebookMark> mnb = ms2.notebook();
        CHECK(mnb.size() == 1 && ms2.events[mnb[0].index].t == ms(9, 12, 0), "Matematik page is the board at 09:12");
    }
    // a torn last line (power cut while writing) is ignored
    if (!sessions.isEmpty()) {
        QFile j(sessions[0].dir + "/events.jsonl");
        if (j.open(QIODevice::Append)) {
            j.write("{\"seq\":99,\"t\":12");
            j.close();
        }
        SessionReader sr;
        CHECK(sr.open(sessions[0].dir) && sr.events.size() >= 1, "torn journal line is ignored");
    }
    printf(failures ? "\n%d FAILURES\n" : "\nALL OK\n", failures);
    return failures ? 1 : 0;
}
