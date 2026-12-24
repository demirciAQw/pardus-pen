#include <utils/Recorder.h>

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QPainter>
#include <QPdfWriter>
#include <QPageSize>
#include <QPageLayout>
#include <QImageWriter>
#include <QImageReader>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTextStream>
#include <QFont>
#include <QFontMetrics>
#include <QMutexLocker>

#include <algorithm>
#include <cstring>

#include <unistd.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/syscall.h>

// ------------------------------------------------------------------
// helpers
// ------------------------------------------------------------------

namespace rec {

qint64 nowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

QString defaultRoot() {
    QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (docs.isEmpty()) {
        docs = QDir::homePath();
    }
    return docs + QStringLiteral("/Pardus Kalem Kayıtları");
}

bool isInk(quint32 px) {
    return qAlpha(px) > 24;
}

qint64 countInk(const QImage &img) {
    qint64 n = 0;
    for (int y = 0; y < img.height(); y++) {
        const quint32 *line = reinterpret_cast<const quint32 *>(img.constScanLine(y));
        for (int x = 0; x < img.width(); x++) {
            if (isInk(line[x])) n++;
        }
    }
    return n;
}

static QString normalizeKey(QString s) {
    s = s.trimmed().toLower();
    const QString from = QStringLiteral("çğıöşüâîûi̇");
    const QString to = QStringLiteral("cgiosuaiui");
    QString out;
    for (QChar c : s) {
        if (c == QChar(0x0307)) continue; // combining dot from İ.toLower()
        int i = from.indexOf(c);
        out += (i >= 0 && i < to.size()) ? to[i] : c;
    }
    return out;
}

static int parseMinutes(const QString &s, bool *ok) {
    QStringList p = s.trimmed().split(QRegularExpression(QStringLiteral("[:.]")));
    *ok = false;
    if (p.size() != 2) return 0;
    bool a = false, b = false;
    int h = p[0].toInt(&a);
    int m = p[1].toInt(&b);
    if (!a || !b || h < 0 || h > 23 || m < 0 || m > 59) return 0;
    *ok = true;
    return h * 60 + m;
}

bool Timetable::load(const QString &path) {
    times.clear();
    lessons.clear();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    const QString text = QString::fromUtf8(f.readAll());
    static const QMap<QString, int> days = {
        {QStringLiteral("pazartesi"), 1}, {QStringLiteral("sali"), 2},
        {QStringLiteral("carsamba"), 3}, {QStringLiteral("persembe"), 4},
        {QStringLiteral("cuma"), 5}, {QStringLiteral("cumartesi"), 6},
        {QStringLiteral("pazar"), 7},
    };
    for (QString line : text.split(QLatin1Char('\n'))) {
        int hash = line.indexOf(QLatin1Char('#'));
        if (hash >= 0) line = line.left(hash);
        int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0) eq = line.indexOf(QLatin1Char(':'));
        if (eq < 0) continue;
        QString key = normalizeKey(line.left(eq));
        QString value = line.mid(eq + 1).trimmed();
        if (key == QStringLiteral("saatler") || key == QStringLiteral("ders saatleri")) {
            for (QString part : value.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts)) {
                part.replace(QChar(0x2013), QLatin1Char('-'));
                QStringList se = part.split(QLatin1Char('-'));
                if (se.size() != 2) continue;
                bool ok1 = false, ok2 = false;
                LessonTime lt;
                lt.start = parseMinutes(se[0], &ok1);
                lt.end = parseMinutes(se[1], &ok2);
                if (ok1 && ok2 && lt.end > lt.start) times.append(lt);
            }
        } else if (days.contains(key)) {
            QStringList names;
            for (const QString &n : value.split(QLatin1Char(','))) names << n.trimmed();
            while (!names.isEmpty() && names.last().isEmpty()) names.removeLast();
            lessons[days[key]] = names;
        }
    }
    std::sort(times.begin(), times.end(), [](const LessonTime &a, const LessonTime &b) {
        return a.start < b.start;
    });
    return true;
}

int Timetable::slotAt(const QDateTime &time) const {
    int m = time.time().hour() * 60 + time.time().minute();
    for (int i = 0; i < times.size(); i++) {
        if (m >= times[i].start && m < times[i].end) return i;
    }
    return -1;
}

int Timetable::nearestSlot(const QDateTime &time, int toleranceMin) const {
    int s = slotAt(time);
    if (s >= 0) return s;
    int m = time.time().hour() * 60 + time.time().minute();
    int best = -1, bestDist = toleranceMin + 1;
    for (int i = 0; i < times.size(); i++) {
        int d = (m < times[i].start) ? times[i].start - m : m - times[i].end + 1;
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

QString Timetable::lessonAt(const QDateTime &time) const {
    int s = nearestSlot(time, 10);
    if (s < 0) return QString();
    const QStringList names = lessons.value(time.date().dayOfWeek());
    return s < names.size() ? names[s] : QString();
}

QStringList Timetable::allLessons() const {
    QStringList all;
    for (auto it = lessons.begin(); it != lessons.end(); ++it) {
        for (const QString &n : it.value()) {
            if (!n.isEmpty() && !all.contains(n)) all << n;
        }
    }
    all.sort(Qt::CaseInsensitive);
    return all;
}

QString Timetable::templateText() {
    return QStringLiteral(
        "# Pardus Kalem ders programı\n"
        "#\n"
        "# Bu dosya doldurulursa kayıtlar ders saatlerine göre ayrı oturumlara\n"
        "# bölünür ve ders adları otomatik yazılır. Doldurulmazsa kayıt yine\n"
        "# yapılır, ders adını Kayıtlar penceresinden elle yazabilirsiniz.\n"
        "#\n"
        "# Satır başındaki # işaretini silerek kendi saatlerinizi yazın.\n"
        "# saatler = 08:30-09:10, 09:20-10:00, 10:10-10:50, 11:00-11:40, 11:50-12:30, 13:20-14:00, 14:10-14:50, 15:00-15:40\n"
        "#\n"
        "# Her gün için dersleri saat sırasıyla virgülle ayırarak yazın.\n"
        "# Boş ders saati için iki virgül arasını boş bırakın.\n"
        "# pazartesi = Matematik, Matematik, Türkçe, Türkçe, Fizik, Kimya, Tarih, Coğrafya\n"
        "# salı      = \n"
        "# çarşamba  = \n"
        "# perşembe  = \n"
        "# cuma      = \n");
}

QString timetablePath(const QString &root) {
    return root + QStringLiteral("/ders-programi.txt");
}

QString formatDuration(qint64 ms) {
    qint64 min = ms / 60000;
    if (min < 60) return QStringLiteral("%1 dk").arg(min);
    return QStringLiteral("%1 sa %2 dk").arg(min / 60).arg(min % 60);
}

QString kindName(const QString &kind) {
    static const QMap<QString, QString> names = {
        {QStringLiteral("stroke"), QStringLiteral("kalem")},
        {QStringLiteral("erase"), QStringLiteral("silgi")},
        {QStringLiteral("shape"), QStringLiteral("şekil")},
        {QStringLiteral("text"), QStringLiteral("yazı")},
        {QStringLiteral("select"), QStringLiteral("seçim")},
        {QStringLiteral("undo"), QStringLiteral("geri al")},
        {QStringLiteral("redo"), QStringLiteral("ileri al")},
        {QStringLiteral("clear"), QStringLiteral("temizle")},
        {QStringLiteral("page"), QStringLiteral("sayfa değişti")},
        {QStringLiteral("start"), QStringLiteral("önceki dersten kalan")},
        {QStringLiteral("end"), QStringLiteral("son hali")},
        {QStringLiteral("manual"), QStringLiteral("elle eklendi")},
        {QStringLiteral("screen"), QStringLiteral("ekran")},
        {QStringLiteral("keep"), QStringLiteral("ara kayıt")},
    };
    if (kind == QStringLiteral("erase-why")) return QStringLiteral("silinmeden önce");
    return names.value(kind, kind);
}

QString markName(const QString &why) {
    if (why == QStringLiteral("erase")) return QStringLiteral("silinmeden önce");
    if (why == QStringLiteral("clear")) return QStringLiteral("temizlenmeden önce");
    if (why == QStringLiteral("undo")) return QStringLiteral("geri alınmadan önce");
    if (why == QStringLiteral("end")) return QStringLiteral("son hali");
    if (why == QStringLiteral("manual")) return QStringLiteral("elle eklendi");
    return kindName(why);
}

QString dayName(const QDate &date) {
    static const char *names[] = {"", "Pazartesi", "Salı", "Çarşamba", "Perşembe",
                                  "Cuma", "Cumartesi", "Pazar"};
    int d = date.dayOfWeek();
    if (d < 1 || d > 7) return QString();
    return QString::fromUtf8(names[d]);
}

static QColor pageColor(int pageType, const QImage &ink) {
    if (pageType == PAGE_BLACK) return QColor(Qt::black);
    if (pageType == PAGE_WHITE) return QColor(Qt::white);
    // transparent board: white paper unless the ink is mostly light
    qint64 sum = 0, n = 0;
    int step = std::max(1, ink.width() / 320);
    for (int y = 0; y < ink.height(); y += step) {
        const quint32 *line = reinterpret_cast<const quint32 *>(ink.constScanLine(y));
        for (int x = 0; x < ink.width(); x += step) {
            quint32 px = line[x];
            int a = qAlpha(px);
            if (a > 24) {
                // un-premultiply roughly
                sum += (qRed(px) + qGreen(px) + qBlue(px)) * 255 / (3 * a);
                n++;
            }
        }
    }
    if (n > 0 && sum / n > 205) return QColor(0x30, 0x30, 0x30);
    return QColor(Qt::white);
}

} // namespace rec

using namespace rec;

bool RecEvent::isInkEvent() const {
    return kind != QStringLiteral("screen") && kind != QStringLiteral("bg");
}

static QJsonObject eventToJson(const RecEvent &ev) {
    QJsonObject o;
    o[QStringLiteral("seq")] = ev.seq;
    o[QStringLiteral("t")] = ev.t;
    o[QStringLiteral("p")] = ev.page;
    o[QStringLiteral("k")] = ev.kind;
    if (ev.key) o[QStringLiteral("key")] = true;
    if (!ev.rect.isEmpty()) {
        o[QStringLiteral("x")] = ev.rect.x();
        o[QStringLiteral("y")] = ev.rect.y();
        o[QStringLiteral("w")] = ev.rect.width();
        o[QStringLiteral("h")] = ev.rect.height();
    }
    o[QStringLiteral("W")] = ev.full.width();
    o[QStringLiteral("H")] = ev.full.height();
    o[QStringLiteral("ink")] = ev.ink;
    o[QStringLiteral("add")] = ev.added;
    o[QStringLiteral("del")] = ev.removed;
    o[QStringLiteral("bg")] = ev.bg;
    o[QStringLiteral("ov")] = ev.ov;
    if (!ev.file.isEmpty()) o[QStringLiteral("f")] = ev.file;
    if (!ev.merged.isEmpty()) {
        QJsonArray ts;
        for (qint64 t : ev.merged) ts.append((double)t);
        o[QStringLiteral("ts")] = ts;
    }
    return o;
}

static bool eventFromJson(const QJsonObject &o, RecEvent &ev) {
    if (!o.contains(QStringLiteral("seq")) || !o.contains(QStringLiteral("t"))) return false;
    ev.seq = (qint64)o.value(QStringLiteral("seq")).toDouble();
    ev.t = (qint64)o.value(QStringLiteral("t")).toDouble();
    ev.page = o.value(QStringLiteral("p")).toInt();
    ev.kind = o.value(QStringLiteral("k")).toString();
    ev.key = o.value(QStringLiteral("key")).toBool();
    ev.rect = QRect(o.value(QStringLiteral("x")).toInt(), o.value(QStringLiteral("y")).toInt(),
                    o.value(QStringLiteral("w")).toInt(), o.value(QStringLiteral("h")).toInt());
    ev.full = QSize(o.value(QStringLiteral("W")).toInt(), o.value(QStringLiteral("H")).toInt());
    ev.ink = (qint64)o.value(QStringLiteral("ink")).toDouble();
    ev.added = (qint64)o.value(QStringLiteral("add")).toDouble();
    ev.removed = (qint64)o.value(QStringLiteral("del")).toDouble();
    ev.bg = o.value(QStringLiteral("bg")).toInt(PAGE_WHITE);
    ev.ov = o.value(QStringLiteral("ov")).toInt(OVERLAY_BLANK);
    ev.file = o.value(QStringLiteral("f")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("ts")).toArray()) ev.merged.append((qint64)v.toDouble());
    // never allow paths outside of the session directory
    if (ev.file.contains(QStringLiteral("..")) || ev.file.startsWith(QLatin1Char('/'))) ev.file.clear();
    return true;
}

static QJsonObject readJsonFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QJsonObject();
    return QJsonDocument::fromJson(f.readAll()).object();
}

static bool writeJsonFile(const QString &path, const QJsonObject &o) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return f.commit();
}

// ------------------------------------------------------------------
// Recorder (worker thread)
// ------------------------------------------------------------------

static Recorder *instance = nullptr;

Recorder::Recorder(const Config &c) : cfg(c) {
    if (cfg.root.isEmpty()) cfg.root = defaultRoot();
    if (cfg.keyEvery < 2) cfg.keyEvery = 40;
    if (cfg.idleSplitMin <= 0) cfg.idleSplitMin = 25;
    if (cfg.maxPagesInRam < 2) cfg.maxPagesInRam = 2;
    evictDir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
               + QStringLiteral("/pardus-pen-kayit/") + QString::number(getpid());
}

void Recorder::init(const Config &cfg) {
    if (instance || !cfg.enabled) return;
    instance = new Recorder(cfg);
    instance->start(QThread::LowestPriority);
}

void Recorder::shutdown() {
    Recorder *r = instance;
    if (!r) return;
    instance = nullptr;
    {
        QMutexLocker lock(&r->mtx);
        r->stopping = true;
        r->cond.wakeAll();
    }
    // the queue is short, this normally returns in a few milliseconds
    if (r->wait(10000)) {
        delete r;
    }
}

Recorder *Recorder::get() {
    return instance;
}

QString Recorder::currentSessionDir() {
    QMutexLocker lock(&mtx);
    return sessionDirShared;
}

static bool isAdditiveKind(const QString &k) {
    return k == QStringLiteral("stroke") || k == QStringLiteral("shape") ||
           k == QStringLiteral("text");
}

void Recorder::capture(const QImage &ink, int page, const QString &kind,
                       int pageType, int overlayType, qint64 t) {
    if (ink.isNull()) return;
    Item it;
    it.type = INK;
    it.t = t > 0 ? t : nowMs();
    it.page = page;
    it.kind = kind;
    it.img = ink; // implicitly shared, no copy here
    it.bg = pageType;
    it.ov = overlayType;
    QMutexLocker lock(&mtx);
    if (stopping) return;
    if (queue.size() >= 24 && isAdditiveKind(kind) && !queue.isEmpty()) {
        // The disk is very slow. Two consecutive pen strokes on the same page
        // can be merged without losing anything that is visible later.
        Item &last = queue.last();
        if (last.type == INK && last.page == page && isAdditiveKind(last.kind)) {
            last.img = ink;
            last.merged.append(last.t);
            last.t = it.t;
            dropped++;
            return;
        }
    }
    if (queue.size() >= 400) {
        dropped++;
        return;
    }
    queue.append(it);
    cond.wakeOne();
}

void Recorder::captureBackground(const QImage &board, int page, int pageType, int overlayType) {
    Item it;
    it.type = BACKGROUND;
    it.t = nowMs();
    it.page = page;
    it.img = board;
    it.bg = pageType;
    it.ov = overlayType;
    QMutexLocker lock(&mtx);
    if (stopping || queue.size() >= 400) return;
    queue.append(it);
    cond.wakeOne();
}

void Recorder::captureScreen(const QImage &screen, int page) {
    if (screen.isNull()) return;
    Item it;
    it.type = SCREEN;
    it.t = nowMs();
    it.page = page;
    it.img = screen;
    QMutexLocker lock(&mtx);
    if (stopping || queue.size() >= 24) return; // screens are optional
    queue.append(it);
    cond.wakeOne();
}

void Recorder::flush() {
    QMutexLocker lock(&mtx);
    while (!queue.isEmpty() || busy) {
        idleCond.wait(&mtx, 100);
    }
}

void Recorder::run() {
    // Be nice to the UI: lower CPU and IO priority of this thread only.
    pid_t tid = (pid_t)syscall(SYS_gettid);
    if (setpriority(PRIO_PROCESS, tid, 10) != 0) {
        // not fatal
    }
#ifdef SYS_ioprio_set
    // IOPRIO_WHO_PROCESS = 1, class best-effort (2) level 7
    syscall(SYS_ioprio_set, 1, tid, (2 << 13) | 7);
#endif
    if (!QDir().mkpath(cfg.root)) {
        fprintf(stderr, "pardus-pen: kayıt klasörü oluşturulamadı: %s\n",
                cfg.root.toLocal8Bit().constData());
    }
    QDir().mkpath(evictDir);
    if (!QFileInfo::exists(timetablePath(cfg.root))) {
        QFile f(timetablePath(cfg.root));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            f.write(Timetable::templateText().toUtf8());
        }
    }
    tt.load(timetablePath(cfg.root));
    cleanupOld();

    for (;;) {
        Item item;
        {
            QMutexLocker lock(&mtx);
            while (queue.isEmpty() && !stopping) {
                if (!cond.wait(&mtx, 2000)) break;
            }
            if (queue.isEmpty()) {
                if (stopping) break;
                lock.unlock();
                syncIfNeeded(false);
                continue;
            }
            item = queue.takeFirst();
            busy = true;
        }
        process(item);
        {
            QMutexLocker lock(&mtx);
            busy = false;
            if (queue.isEmpty()) idleCond.wakeAll();
        }
    }
    closeSession();
    QDir(evictDir).removeRecursively();
    QMutexLocker lock(&mtx);
    idleCond.wakeAll();
}

void Recorder::process(Item &item) {
    switch (item.type) {
    case INK:
        processInk(item);
        break;
    case BACKGROUND:
        processBackground(item);
        break;
    case SCREEN:
        processScreen(item);
        break;
    }
}

Recorder::PageCache &Recorder::pageCache(int page) {
    PageCache &pc = pagesCache[page];
    if (!pc.loaded) {
        if (!pc.evictFile.isEmpty()) {
            QImage img(pc.evictFile);
            QFile::remove(pc.evictFile);
            pc.evictFile.clear();
            if (!img.isNull()) {
                pc.last = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            }
        }
        pc.loaded = true;
    }
    pc.used = ++useCounter;
    return pc;
}

void Recorder::evictPages(int keep) {
    QList<int> loaded;
    for (auto it = pagesCache.begin(); it != pagesCache.end(); ++it) {
        if (it.value().loaded && !it.value().last.isNull()) loaded << it.key();
    }
    while (loaded.size() > keep) {
        int victim = loaded.first();
        for (int p : loaded) {
            if (pagesCache[p].used < pagesCache[victim].used) victim = p;
        }
        loaded.removeAll(victim);
        PageCache &pc = pagesCache[victim];
        QString file = evictDir + QStringLiteral("/page-%1.png").arg(victim);
        QImageWriter w(file, "png");
        w.setQuality(30);
        if (w.write(pc.last)) {
            pc.evictFile = file;
            pc.last = QImage();
            pc.loaded = false;
        } else {
            break; // keep it in RAM rather than losing it
        }
    }
}

bool Recorder::checkDisk(qint64 t) {
    if (t - lastDiskCheck < 60000 && lastDiskCheck != 0) return !lowDisk;
    lastDiskCheck = t;
    QStorageInfo info(cfg.root);
    info.refresh();
    if (!info.isValid() || cfg.minFreeMb <= 0) {
        lowDisk = false;
        return true;
    }
    bool low = info.bytesAvailable() < (qint64)cfg.minFreeMb * 1024 * 1024;
    if (low && !lowDisk) {
        log(QStringLiteral("Disk dolmak üzere, kayıt duraklatıldı (boş: %1 MB)")
                .arg(info.bytesAvailable() / (1024 * 1024)));
    } else if (!low && lowDisk) {
        log(QStringLiteral("Disk alanı yeterli, kayıt devam ediyor"));
    }
    lowDisk = low;
    return !lowDisk;
}

bool Recorder::ensureSession(qint64 t) {
    QDateTime dt = QDateTime::fromMSecsSinceEpoch(t);
    if (!dir.isEmpty()) {
        bool split = false;
        if (t - lastT > (qint64)cfg.idleSplitMin * 60000) split = true;
        int slot = tt.slotAt(dt);
        if (sessionSlot >= 0 && slot >= 0 && slot != sessionSlot) split = true;
        if (sessionSlot < 0 && slot >= 0 && sessionEvents == 0) sessionSlot = slot;
        if (dt.date() != QDateTime::fromMSecsSinceEpoch(sessionStart).date()) split = true;
        if (split) closeSession();
    }
    if (!checkDisk(t)) return false;
    if (dir.isEmpty()) return openSession(t);
    return true;
}

bool Recorder::openSession(qint64 t) {
    tt.load(timetablePath(cfg.root));
    QDateTime dt = QDateTime::fromMSecsSinceEpoch(t);
    QString base = cfg.root + QLatin1Char('/') + dt.toString(QStringLiteral("yyyy-MM-dd")) +
                   QLatin1Char('/') + dt.toString(QStringLiteral("HH-mm-ss"));
    QString d = base;
    for (int i = 2; QFileInfo::exists(d); i++) d = base + QStringLiteral("-%1").arg(i);
    if (!QDir().mkpath(d + QStringLiteral("/frames"))) {
        log(QStringLiteral("Oturum klasörü oluşturulamadı: ") + d);
        return false;
    }
    journal.setFileName(d + QStringLiteral("/events.jsonl"));
    if (!journal.open(QIODevice::WriteOnly | QIODevice::Append)) {
        log(QStringLiteral("Olay dosyası açılamadı: ") + journal.fileName());
        return false;
    }
    dir = d;
    seq = 0;
    sessionStart = t;
    lastT = t;
    sessionEvents = 0;
    slotCounts.clear();
    sessionSlot = tt.nearestSlot(dt, 10);
    for (auto it = pagesCache.begin(); it != pagesCache.end(); ++it) {
        it.value().inSession = false;
        it.value().sinceKey = 0;
        if (it.value().bgKnown) it.value().bgDirty = true;
    }
    writeSessionInfo(false);
    {
        QMutexLocker lock(&mtx);
        sessionDirShared = dir;
    }
    return true;
}

void Recorder::closeSession() {
    if (dir.isEmpty()) return;
    writeSessionInfo(true);
    syncIfNeeded(true);
    journal.close();
    dir.clear();
    QMutexLocker lock(&mtx);
    sessionDirShared.clear();
}

void Recorder::writeSessionInfo(bool closed) {
    QJsonObject o;
    o[QStringLiteral("version")] = 1;
    o[QStringLiteral("start")] = sessionStart;
    o[QStringLiteral("end")] = lastT;
    o[QStringLiteral("closed")] = closed;
    o[QStringLiteral("events")] = sessionEvents;
    int slot = sessionSlot;
    int best = 0;
    for (auto it = slotCounts.begin(); it != slotCounts.end(); ++it) {
        if (it.value() > best) {
            best = it.value();
            slot = it.key();
        }
    }
    o[QStringLiteral("slot")] = slot;
    o[QStringLiteral("host")] = QSysInfo::machineHostName();
    o[QStringLiteral("user")] = QString::fromLocal8Bit(qgetenv("USER"));
    o[QStringLiteral("width")] = boardSize.width();
    o[QStringLiteral("height")] = boardSize.height();
    o[QStringLiteral("app")] = QStringLiteral("pardus-pen");
    writeJsonFile(dir + QStringLiteral("/session.json"), o);
}

void Recorder::writeEvent(const RecEvent &ev) {
    QByteArray line = QJsonDocument(eventToJson(ev)).toJson(QJsonDocument::Compact);
    line += '\n';
    if (journal.write(line) != line.size()) {
        log(QStringLiteral("Olay yazılamadı (disk dolu olabilir)"));
        lowDisk = true;
        lastDiskCheck = ev.t;
    }
    journal.flush();
    dirty = true;
    sessionEvents++;
    if (sessionEvents % 25 == 0) writeSessionInfo(false);
}

bool Recorder::writeImage(const QImage &img, const QString &rel, const char *fmt, int quality) {
    QImageWriter w(dir + QLatin1Char('/') + rel, fmt);
    w.setQuality(quality);
    if (!w.write(img)) {
        log(QStringLiteral("Görüntü yazılamadı: %1 (%2)").arg(rel, w.errorString()));
        QFile::remove(dir + QLatin1Char('/') + rel);
        return false;
    }
    unsynced.append(dir + QLatin1Char('/') + rel);
    dirty = true;
    return true;
}

void Recorder::syncIfNeeded(bool force) {
    if (!dirty || !journal.isOpen()) return;
    qint64 now = nowMs();
    if (!force && now - lastSync < 5000) return;
    lastSync = now;
    dirty = false;
    // Smart boards are often switched off at the power button. Push the
    // new frames, the journal and the directory entries to the disk.
    // Only our own files are synced, never the whole file system.
    auto syncPath = [](const QString &path, bool isDir) {
        int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | (isDir ? O_DIRECTORY : 0) | O_CLOEXEC);
        if (fd < 0) return;
        if (isDir) fsync(fd);
        else fdatasync(fd);
        ::close(fd);
    };
    for (const QString &f : unsynced) syncPath(f, false);
    unsynced.clear();
    int fd = journal.handle();
    if (fd >= 0) fdatasync(fd);
    syncPath(dir + QStringLiteral("/frames"), true);
    syncPath(dir, true);
}

void Recorder::writeBackground(int page, PageCache &pc, qint64 t) {
    RecEvent ev;
    ev.seq = seq++;
    ev.t = t;
    ev.page = page;
    ev.kind = QStringLiteral("bg");
    ev.bg = pc.bg;
    ev.ov = pc.ov;
    ev.full = pc.bgImage.size();
    if (!pc.bgImage.isNull()) {
        QString rel = QStringLiteral("frames/%1-bg.png").arg(ev.seq, 6, 10, QLatin1Char('0'));
        if (writeImage(pc.bgImage, rel, "png", 30)) ev.file = rel;
    }
    writeEvent(ev);
    pc.bgDirty = false;
}

void Recorder::processBackground(Item &item) {
    PageCache &pc = pageCache(item.page);
    QImage img = item.img;
    if (item.ov == OVERLAY_BLANK) img = QImage();
    if (pc.bgKnown && pc.bg == item.bg && pc.ov == item.ov && pc.bgImage == img) return;
    pc.bg = item.bg;
    pc.ov = item.ov;
    pc.bgImage = img;
    pc.bgKnown = true;
    pc.bgDirty = true;
    if (!dir.isEmpty() && pc.inSession) writeBackground(item.page, pc, item.t);
}

void Recorder::processScreen(Item &item) {
    if (dir.isEmpty() || lowDisk) return;
    RecEvent ev;
    ev.seq = seq++;
    ev.t = item.t;
    ev.page = item.page;
    ev.kind = QStringLiteral("screen");
    ev.full = item.img.size();
    ev.bg = PAGE_TRANSPARENT;
    QString rel = QStringLiteral("frames/%1-screen.jpg").arg(ev.seq, 6, 10, QLatin1Char('0'));
    if (!writeImage(item.img.convertToFormat(QImage::Format_RGB32), rel, "jpg", 82)) return;
    ev.file = rel;
    writeEvent(ev);
}

void Recorder::processInk(Item &item) {
    QImage img = item.img;
    item.img = QImage();
    if (img.format() != QImage::Format_ARGB32_Premultiplied) {
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    img.setDevicePixelRatio(1.0);
    const int W = img.width();
    const int H = img.height();
    if (W <= 0 || H <= 0) return;

    PageCache &pc = pageCache(item.page);
    const bool sizeChanged = !pc.last.isNull() && pc.last.size() != img.size();
    QImage old = pc.last;
    if (old.isNull() || sizeChanged) {
        old = QImage(img.size(), QImage::Format_ARGB32_Premultiplied);
        old.fill(Qt::transparent);
    }

    // changed rectangle
    int minX = W, minY = H, maxX = -1, maxY = -1;
    const size_t rowBytes = (size_t)W * 4;
    for (int y = 0; y < H; y++) {
        const quint32 *a = reinterpret_cast<const quint32 *>(old.constScanLine(y));
        const quint32 *b = reinterpret_cast<const quint32 *>(img.constScanLine(y));
        if (std::memcmp(a, b, rowBytes) == 0) continue;
        int l = 0;
        while (l < W && a[l] == b[l]) l++;
        int r = W - 1;
        while (r > l && a[r] == b[r]) r--;
        if (l < minX) minX = l;
        if (r > maxX) maxX = r;
        if (y < minY) minY = y;
        maxY = y;
    }
    const bool changed = maxX >= 0;
    if (!changed && !sizeChanged) {
        // Only page visits are interesting without a change, and only when
        // a session already exists.
        if (item.kind != QStringLiteral("page") || dir.isEmpty()) {
            pc.bg = item.bg;
            pc.ov = item.ov;
            return;
        }
    }

    if (!ensureSession(item.t)) return;
    boardSize = img.size();
    lastT = item.t;
    int slot = tt.slotAt(QDateTime::fromMSecsSinceEpoch(item.t));
    if (slot >= 0) slotCounts[slot]++;

    if (pc.bgDirty) writeBackground(item.page, pc, item.t);

    // A page that already had content before this session started:
    // store that content first, so the session is complete on its own.
    if (!pc.inSession) {
        if (!pc.last.isNull() && pc.ink > 0 && !sizeChanged) {
            RecEvent st;
            st.seq = seq++;
            st.t = item.t;
            st.page = item.page;
            st.kind = QStringLiteral("start");
            st.key = true;
            st.full = pc.last.size();
            st.rect = QRect(QPoint(0, 0), st.full);
            st.ink = pc.ink;
            st.bg = pc.bg;
            st.ov = pc.ov;
            QString rel = QStringLiteral("frames/%1-key.png").arg(st.seq, 6, 10, QLatin1Char('0'));
            if (writeImage(pc.last, rel, "png", 30)) {
                st.file = rel;
                writeEvent(st);
            }
        }
        pc.inSession = true;
        pc.sinceKey = 0;
    }

    RecEvent ev;
    ev.seq = seq++;
    ev.t = item.t;
    ev.page = item.page;
    ev.kind = item.kind;
    ev.full = img.size();
    ev.bg = item.bg;
    ev.ov = item.ov;
    ev.merged = item.merged;

    qint64 added = 0, removed = 0;
    if (changed) {
        for (int y = minY; y <= maxY; y++) {
            const quint32 *a = reinterpret_cast<const quint32 *>(old.constScanLine(y));
            const quint32 *b = reinterpret_cast<const quint32 *>(img.constScanLine(y));
            for (int x = minX; x <= maxX; x++) {
                if (a[x] == b[x]) continue;
                bool o = isInk(a[x]);
                bool n = isInk(b[x]);
                if (n && !o) added++;
                else if (o && !n) removed++;
            }
        }
    }
    qint64 baseInk = (pc.last.isNull() || sizeChanged) ? 0 : pc.ink;
    ev.added = added;
    ev.removed = removed;
    ev.ink = std::max<qint64>(0, baseInk + added - removed);

    if (changed || sizeChanged) {
        QRect rect = changed ? QRect(QPoint(minX, minY), QPoint(maxX, maxY)) : QRect();
        qint64 area = (qint64)rect.width() * rect.height();
        bool key = sizeChanged || pc.sinceKey >= cfg.keyEvery || area * 100 > (qint64)W * H * 45;
        QString rel;
        bool ok;
        if (key) {
            rel = QStringLiteral("frames/%1-key.png").arg(ev.seq, 6, 10, QLatin1Char('0'));
            ok = writeImage(img, rel, "png", 30);
            ev.rect = QRect(0, 0, W, H);
        } else {
            rel = QStringLiteral("frames/%1.png").arg(ev.seq, 6, 10, QLatin1Char('0'));
            ok = writeImage(img.copy(rect), rel, "png", 30);
            ev.rect = rect;
        }
        if (!ok) {
            // Could not store the change. Force a keyframe next time so the
            // recording stays consistent, and do not advance the cache.
            pc.sinceKey = cfg.keyEvery;
            seq--;
            return;
        }
        ev.key = key;
        ev.file = rel;
        pc.sinceKey = key ? 0 : pc.sinceKey + 1;
    }
    writeEvent(ev);

    pc.last = img;
    pc.ink = ev.ink;
    pc.bg = item.bg;
    pc.ov = item.ov;
    syncIfNeeded(false);
    evictPages(cfg.maxPagesInRam);
}

void Recorder::cleanupOld() {
    QDir root(cfg.root);
    QStringList days = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QStringList dated;
    for (const QString &d : days) {
        if (QDate::fromString(d, QStringLiteral("yyyy-MM-dd")).isValid()) dated << d;
    }
    QDate today = QDate::currentDate();
    if (cfg.keepDays > 0) {
        for (const QString &d : dated) {
            QDate date = QDate::fromString(d, QStringLiteral("yyyy-MM-dd"));
            if (date.daysTo(today) > cfg.keepDays) {
                QDir(root.filePath(d)).removeRecursively();
                log(QStringLiteral("Eski kayıt silindi: ") + d);
            }
        }
    }
    // Free space protection: never fill the disk of the board. Only
    // recordings older than 30 days are removed automatically.
    if (cfg.minFreeMb > 0) {
        for (const QString &d : dated) {
            QStorageInfo info(cfg.root);
            info.refresh();
            if (!info.isValid() ||
                info.bytesAvailable() >= (qint64)cfg.minFreeMb * 2 * 1024 * 1024) break;
            QDate date = QDate::fromString(d, QStringLiteral("yyyy-MM-dd"));
            if (date.daysTo(today) <= 30) break;
            if (QDir(root.filePath(d)).exists()) {
                QDir(root.filePath(d)).removeRecursively();
                log(QStringLiteral("Disk alanı için eski kayıt silindi: ") + d);
            }
        }
    }
}

void Recorder::log(const QString &msg) {
    QString path = cfg.root + QStringLiteral("/kayit.log");
    QFile f(path);
    if (f.size() > 1024 * 1024) f.remove();
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QString line = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss "))
                       + msg + QLatin1Char('\n');
        f.write(line.toUtf8());
    }
    fprintf(stderr, "pardus-pen kayıt: %s\n", msg.toLocal8Bit().constData());
}

// ------------------------------------------------------------------
// NotebookDetector
// ------------------------------------------------------------------

void NotebookDetector::scaleFor(const QSize &board) {
    if (board.isEmpty()) return;
    double f = (double)board.width() * board.height() / (1920.0 * 1080.0);
    f = std::max(0.3, std::min(4.0, f));
    // ink is roughly proportional to the linear size of the strokes
    double s = std::sqrt(f);
    minInk = (qint64)(minInk * s);
    eraseAbs = (qint64)(eraseAbs * s);
    addMin = (qint64)(addMin * s);
}

void NotebookDetector::emitMark(PageState &ps, int page, int index, qint64 seq, qint64 t,
                                qint64 addedAtState, const QString &why, qint64 lost) {
    NotebookMark m;
    m.index = index;
    m.seq = seq;
    m.page = page;
    m.t = t;
    m.t0 = ps.firstT >= 0 ? ps.firstT : t;
    m.why = why;
    m.lost = lost;
    marks.append(m);
    ps.hasMark = true;
    ps.added = std::max<qint64>(0, ps.added - addedAtState);
    ps.smallErased = 0;
    ps.firstT = -1;
}

void NotebookDetector::closeRun(PageState &ps, int page) {
    if (!ps.inRun) return;
    ps.inRun = false;
    qint64 thr = std::max(eraseAbs, (qint64)(eraseRel * ps.runInk));
    bool big = ps.runErased >= thr;
    bool accumulated = ps.smallErased + ps.runErased >= thr;
    bool worth = ps.runIndex >= 0 && ps.runInk >= minInk &&
                 (ps.runAdded >= addMin || (!ps.hasMark && ps.runAdded > 0));
    if ((big || accumulated) && worth) {
        QString why = QStringLiteral("erase");
        if (ps.runKind == QStringLiteral("clear")) why = QStringLiteral("clear");
        else if (ps.runKind == QStringLiteral("undo")) why = QStringLiteral("undo");
        emitMark(ps, page, ps.runIndex, ps.runSeq, ps.runT, ps.runAdded, why,
                 ps.runErased + (big ? 0 : ps.smallErased));
    } else {
        ps.smallErased += ps.runErased;
    }
}

void NotebookDetector::feed(int index, const RecEvent &ev) {
    PageState &ps = st[ev.page];
    auto setPrev = [&]() {
        ps.prevIndex = index;
        ps.prevSeq = ev.seq;
        ps.prevInk = ev.ink;
        ps.prevT = ev.t;
    };
    if (ev.kind == QStringLiteral("start")) {
        // content from the previous lesson, already in that notebook
        setPrev();
        return;
    }
    if (ev.added == 0 && ev.removed == 0) {
        setPrev();
        return;
    }
    if (ps.inRun && ev.kind == QStringLiteral("redo") && ev.added > 0) {
        // undo followed by redo: the content came back, nothing was lost
        ps.runErased -= ev.added;
        if (ps.runErased <= 0) {
            ps.inRun = false;
            ps.runErased = 0;
        }
        ps.added += std::max<qint64>(0, ev.added - ev.removed);
        setPrev();
        return;
    }
    bool erasing = ev.removed > 0 && ev.added * 2 < ev.removed;
    if (erasing) {
        if (!ps.inRun) {
            ps.inRun = true;
            ps.runIndex = ps.prevIndex;
            ps.runSeq = ps.prevSeq;
            ps.runInk = ps.prevInk;
            ps.runT = ps.prevT;
            ps.runAdded = ps.added;
            ps.runErased = 0;
            ps.runKind = ev.kind;
        }
        ps.runErased += ev.removed;
        if (ev.kind == QStringLiteral("clear")) ps.runKind = ev.kind;
        ps.added += ev.added;
    } else {
        closeRun(ps, ev.page);
        if (ps.firstT < 0) ps.firstT = ev.t;
        ps.added += ev.added;
        ps.smallErased += ev.removed;
    }
    setPrev();
}

QList<NotebookMark> NotebookDetector::finish() {
    for (auto it = st.begin(); it != st.end(); ++it) {
        PageState &ps = it.value();
        closeRun(ps, it.key());
        if (ps.prevIndex >= 0 && ps.prevInk >= minInk &&
            (ps.added >= addMin || (!ps.hasMark && ps.added > 0))) {
            emitMark(ps, it.key(), ps.prevIndex, ps.prevSeq, ps.prevT, ps.added,
                     QStringLiteral("end"), 0);
        }
    }
    std::sort(marks.begin(), marks.end(), [](const NotebookMark &a, const NotebookMark &b) {
        return a.t != b.t ? a.t < b.t : a.seq < b.seq;
    });
    QList<NotebookMark> out = marks;
    marks.clear();
    st.clear();
    return out;
}

// ------------------------------------------------------------------
// SessionReader
// ------------------------------------------------------------------

bool SessionReader::open(const QString &d) {
    dir = d;
    events.clear();
    screens.clear();
    backgrounds.clear();
    manual.clear();
    hidden.clear();
    cacheIndex = -1;
    cachePage = -1;
    cacheImage = QImage();
    bgCache.clear();
    start = end = 0;

    QFile f(dir + QStringLiteral("/events.jsonl"));
    if (!f.open(QIODevice::ReadOnly)) return false;
    while (!f.atEnd()) {
        QByteArray line = f.readLine().trimmed();
        if (line.isEmpty()) continue;
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) continue; // torn last line
        RecEvent ev;
        if (!eventFromJson(doc.object(), ev)) continue;
        if (start == 0 || ev.t < start) start = ev.t;
        if (ev.t > end) end = ev.t;
        if (ev.kind == QStringLiteral("screen")) screens.append(ev);
        else if (ev.kind == QStringLiteral("bg")) backgrounds.append(ev);
        else events.append(ev);
    }
    QJsonObject label = readJsonFile(dir + QStringLiteral("/label.json"));
    for (const QJsonValue &v : label.value(QStringLiteral("manual")).toArray())
        manual.insert((qint64)v.toDouble());
    for (const QJsonValue &v : label.value(QStringLiteral("hidden")).toArray())
        hidden.insert((qint64)v.toDouble());
    Timetable tt;
    tt.load(timetablePath(QFileInfo(dir).dir().absolutePath() + QStringLiteral("/..")));
    info = readSessionInfo(dir, tt);
    return true;
}

int SessionReader::indexOfSeq(qint64 seq) const {
    int lo = 0, hi = events.size() - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (events[mid].seq == seq) return mid;
        if (events[mid].seq < seq) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

QImage SessionReader::loadFrame(const QString &file) const {
    if (file.isEmpty()) return QImage();
    QImageReader r(dir + QLatin1Char('/') + file);
    r.setAutoTransform(false);
    QImage img = r.read();
    if (img.isNull()) return img;
    return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QImage SessionReader::inkAt(int index) {
    if (index < 0 || index >= events.size()) return QImage();
    const int page = events[index].page;
    QSize full = events[index].full;
    if (full.isEmpty()) full = QSize(1920, 1080);

    int from;
    QImage img;
    if (cachePage == page && cacheIndex >= 0 && cacheIndex <= index && !cacheImage.isNull()) {
        img = cacheImage;
        from = cacheIndex + 1;
    } else {
        int key = -1;
        for (int i = index; i >= 0; i--) {
            if (events[i].page == page && events[i].key && !events[i].file.isEmpty()) {
                QImage k = loadFrame(events[i].file);
                if (!k.isNull()) {
                    img = k;
                    key = i;
                    break;
                }
            }
        }
        if (key < 0) {
            img = QImage(full, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
        }
        from = key + 1;
    }
    {
        QPainter p;
        bool active = false;
        for (int i = from; i <= index; i++) {
            const RecEvent &ev = events[i];
            if (ev.page != page || ev.file.isEmpty()) continue;
            QImage patch = loadFrame(ev.file);
            if (patch.isNull()) continue;
            if (ev.key) {
                if (active) {
                    p.end();
                    active = false;
                }
                img = patch;
                continue;
            }
            if (img.size() != ev.full && !ev.full.isEmpty()) {
                if (active) {
                    p.end();
                    active = false;
                }
                QImage resized(ev.full, QImage::Format_ARGB32_Premultiplied);
                resized.fill(Qt::transparent);
                QPainter rp(&resized);
                rp.drawImage(0, 0, img);
                rp.end();
                img = resized;
            }
            if (!active) {
                p.begin(&img);
                p.setCompositionMode(QPainter::CompositionMode_Source);
                active = true;
            }
            p.drawImage(ev.rect.topLeft(), patch);
        }
        if (active) p.end();
    }
    cachePage = page;
    cacheIndex = index;
    cacheImage = img;
    return img;
}

QImage SessionReader::backgroundFor(int index, const QImage &ink) {
    const RecEvent &ev = events[index];
    const RecEvent *bg = nullptr;
    for (const RecEvent &b : backgrounds) {
        if (b.page == ev.page && b.seq < ev.seq) bg = &b;
    }
    QImage out(ink.size(), QImage::Format_RGB32);
    out.fill(pageColor(ev.bg, ink));
    if (bg && !bg->file.isEmpty() && bg->ov == ev.ov) {
        if (!bgCache.contains(bg->file)) bgCache[bg->file] = loadFrame(bg->file);
        QImage b = bgCache[bg->file];
        if (!b.isNull()) {
            QPainter p(&out);
            p.drawImage(QRect(QPoint(0, 0), out.size()), b);
        }
    }
    return out;
}

QImage SessionReader::boardAt(int index) {
    QImage ink = inkAt(index);
    if (ink.isNull()) return ink;
    QImage out = backgroundFor(index, ink);
    QPainter p(&out);
    p.drawImage(0, 0, ink);
    p.end();
    return out;
}

QImage SessionReader::pageImage(const NotebookMark &mark, bool *fromScreen) {
    if (fromScreen) *fromScreen = false;
    if (mark.index < 0 || mark.index >= events.size()) return QImage();
    const RecEvent &ev = events[mark.index];
    if (ev.bg == PAGE_TRANSPARENT && !screens.isEmpty()) {
        // a desktop snapshot taken after this state and before the next
        // change shows exactly what the students saw
        qint64 nextSeq = mark.index + 1 < events.size() ? events[mark.index + 1].seq
                                                        : std::numeric_limits<qint64>::max();
        for (const RecEvent &s : screens) {
            if (s.seq > ev.seq && s.seq < nextSeq && s.page == ev.page) {
                QImage img = loadFrame(s.file);
                if (!img.isNull()) {
                    if (fromScreen) *fromScreen = true;
                    return img.convertToFormat(QImage::Format_RGB32);
                }
            }
        }
    }
    return boardAt(mark.index);
}

QList<NotebookMark> SessionReader::detected() {
    NotebookDetector d;
    if (!events.isEmpty()) d.scaleFor(events.first().full);
    for (int i = 0; i < events.size(); i++) d.feed(i, events[i]);
    return d.finish();
}

QList<NotebookMark> SessionReader::notebook() {
    QList<NotebookMark> out;
    QSet<qint64> seen;
    for (const NotebookMark &m : detected()) {
        if (hidden.contains(m.seq) || seen.contains(m.seq)) continue;
        seen.insert(m.seq);
        out.append(m);
    }
    for (qint64 s : manual) {
        if (seen.contains(s) || hidden.contains(s)) continue;
        int i = indexOfSeq(s);
        if (i < 0) continue;
        NotebookMark m;
        m.index = i;
        m.seq = s;
        m.page = events[i].page;
        m.t = events[i].t;
        m.t0 = events[i].t;
        m.why = QStringLiteral("manual");
        seen.insert(s);
        out.append(m);
    }
    std::sort(out.begin(), out.end(), [](const NotebookMark &a, const NotebookMark &b) {
        return a.t != b.t ? a.t < b.t : a.seq < b.seq;
    });
    return out;
}

static QJsonArray seqArray(const QSet<qint64> &s) {
    QList<qint64> l(s.begin(), s.end());
    std::sort(l.begin(), l.end());
    QJsonArray a;
    for (qint64 v : l) a.append((double)v);
    return a;
}

bool SessionReader::saveLabel(const QString &lesson, const QString &note) {
    QJsonObject o = readJsonFile(dir + QStringLiteral("/label.json"));
    o[QStringLiteral("ders")] = lesson.trimmed();
    o[QStringLiteral("not")] = note.trimmed();
    bool ok = writeJsonFile(dir + QStringLiteral("/label.json"), o);
    if (ok) {
        info.lesson = lesson.trimmed();
        info.manualLesson = !info.lesson.isEmpty();
        info.note = note.trimmed();
    }
    return ok;
}

bool SessionReader::saveMarks() {
    QJsonObject o = readJsonFile(dir + QStringLiteral("/label.json"));
    o[QStringLiteral("manual")] = seqArray(manual);
    o[QStringLiteral("hidden")] = seqArray(hidden);
    return writeJsonFile(dir + QStringLiteral("/label.json"), o);
}

// ------------------------------------------------------------------
// session listing
// ------------------------------------------------------------------

SessionInfo readSessionInfo(const QString &dir, const Timetable &tt) {
    SessionInfo s;
    s.dir = dir;
    QJsonObject o = readJsonFile(dir + QStringLiteral("/session.json"));
    s.start = (qint64)o.value(QStringLiteral("start")).toDouble();
    s.end = (qint64)o.value(QStringLiteral("end")).toDouble();
    s.events = o.value(QStringLiteral("events")).toInt();
    s.slot = o.value(QStringLiteral("slot")).toInt(-1);
    s.host = o.value(QStringLiteral("host")).toString();
    s.user = o.value(QStringLiteral("user")).toString();
    if (!o.value(QStringLiteral("closed")).toBool() || s.start == 0) {
        // the app was killed or the power went off: read the journal
        QFile f(dir + QStringLiteral("/events.jsonl"));
        if (f.open(QIODevice::ReadOnly)) {
            int n = 0;
            while (!f.atEnd()) {
                QByteArray line = f.readLine().trimmed();
                QJsonDocument doc = QJsonDocument::fromJson(line);
                if (!doc.isObject()) continue;
                qint64 t = (qint64)doc.object().value(QStringLiteral("t")).toDouble();
                if (t <= 0) continue;
                if (s.start == 0 || t < s.start) s.start = t;
                if (t > s.end) s.end = t;
                n++;
            }
            s.events = n;
        }
    }
    if (s.start == 0) {
        // fall back to the directory name
        QFileInfo fi(dir);
        QDateTime dt = QDateTime::fromString(fi.dir().dirName() + QLatin1Char(' ') + fi.fileName().left(8),
                                             QStringLiteral("yyyy-MM-dd HH-mm-ss"));
        if (dt.isValid()) s.start = s.end = dt.toMSecsSinceEpoch();
    }
    QJsonObject label = readJsonFile(dir + QStringLiteral("/label.json"));
    s.lesson = label.value(QStringLiteral("ders")).toString().trimmed();
    s.note = label.value(QStringLiteral("not")).toString();
    s.manualLesson = !s.lesson.isEmpty();
    if (s.lesson.isEmpty() && s.start > 0) {
        QDateTime dt = QDateTime::fromMSecsSinceEpoch(s.start);
        if (s.slot >= 0) {
            QStringList names = tt.lessons.value(dt.date().dayOfWeek());
            if (s.slot < names.size()) s.lesson = names[s.slot];
        }
        if (s.lesson.isEmpty()) s.lesson = tt.lessonAt(dt);
    }
    return s;
}

QList<SessionInfo> listSessions(const QString &root, const Timetable &tt) {
    QList<SessionInfo> out;
    QDir r(root);
    for (const QString &day : r.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed)) {
        if (!QDate::fromString(day, QStringLiteral("yyyy-MM-dd")).isValid()) continue;
        QDir d(r.filePath(day));
        for (const QString &sess : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed)) {
            QString path = d.filePath(sess);
            if (!QFileInfo::exists(path + QStringLiteral("/events.jsonl"))) continue;
            out.append(readSessionInfo(path, tt));
        }
    }
    std::sort(out.begin(), out.end(), [](const SessionInfo &a, const SessionInfo &b) {
        return a.start > b.start;
    });
    return out;
}

// ------------------------------------------------------------------
// PDF export
// ------------------------------------------------------------------

bool exportNotebookPdf(const QStringList &sessionDirs, const QString &pdfPath,
                       const NotebookExportOptions &opt, QString *error, int *pageCount) {
    if (pageCount) *pageCount = 0;
    struct Entry {
        QString dir;
        SessionInfo info;
        QList<NotebookMark> marks;
    };
    QList<Entry> entries;
    int total = 0;
    for (const QString &d : sessionDirs) {
        SessionReader r;
        if (!r.open(d)) continue;
        Entry e;
        e.dir = d;
        e.info = r.info;
        e.marks = r.notebook();
        total += e.marks.size();
        if (!e.marks.isEmpty()) entries.append(e);
    }
    if (total == 0) {
        if (error) *error = QStringLiteral("Seçilen kayıtlarda deftere aktarılacak sayfa bulunamadı.");
        return false;
    }

    QPdfWriter writer(pdfPath);
    writer.setCreator(QStringLiteral("Pardus Kalem"));
    writer.setTitle(opt.title.isEmpty() ? QStringLiteral("Ders defteri") : opt.title);
    writer.setResolution(std::max(72, opt.dpi));
    writer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), QPageLayout::Landscape,
                                     QMarginsF(8, 8, 8, 8), QPageLayout::Millimeter));
    QPainter p;
    if (!p.begin(&writer)) {
        if (error) *error = QStringLiteral("PDF dosyası yazılamadı: ") + pdfPath;
        return false;
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRect area(QPoint(0, 0), QSize(writer.width(), writer.height()));
    QFont headerFont(QStringLiteral("Sans Serif"));
    headerFont.setPointSizeF(10);
    QFont titleFont(QStringLiteral("Sans Serif"));
    titleFont.setPointSizeF(26);
    titleFont.setBold(true);

    bool first = true;
    // cover page for multi lesson notebooks
    if (!opt.title.isEmpty()) {
        p.setFont(titleFont);
        QRect titleRect = area.adjusted(0, area.height() / 6, 0, 0);
        p.drawText(titleRect, Qt::AlignHCenter | Qt::AlignTop, opt.title);
        QFont listFont(QStringLiteral("Sans Serif"));
        listFont.setPointSizeF(11);
        p.setFont(listFont);
        QStringList lines;
        int pageNo = 2;
        for (const Entry &e : entries) {
            QDateTime s = QDateTime::fromMSecsSinceEpoch(e.info.start);
            QDateTime en = QDateTime::fromMSecsSinceEpoch(e.info.end);
            lines << QStringLiteral("%1 %2  %3–%4   %5   (%6 sayfa, s. %7)")
                         .arg(s.toString(QStringLiteral("dd.MM.yyyy")), dayName(s.date()),
                              s.toString(QStringLiteral("HH:mm")), en.toString(QStringLiteral("HH:mm")),
                              e.info.lesson.isEmpty() ? QStringLiteral("-") : e.info.lesson)
                         .arg(e.marks.size())
                         .arg(pageNo);
            pageNo += e.marks.size();
        }
        if (lines.size() > 40) {
            int extra = lines.size() - 40;
            lines = lines.mid(0, 40);
            lines << QStringLiteral("... ve %1 ders daha").arg(extra);
        }
        QFontMetrics fm(listFont, &writer);
        int y = titleRect.top() + QFontMetrics(titleFont, &writer).height() * 2;
        for (const QString &l : lines) {
            p.drawText(QRect(area.left() + area.width() / 8, y, area.width() * 3 / 4, fm.height()),
                       Qt::AlignLeft | Qt::AlignVCenter, l);
            y += fm.height();
        }
        first = false;
    }

    int written = 0;
    for (const Entry &e : entries) {
        SessionReader r;
        if (!r.open(e.dir)) continue;
        int n = 0;
        for (const NotebookMark &m : e.marks) {
            n++;
            QImage img = r.pageImage(m);
            if (img.isNull()) continue;
            if (!first) writer.newPage();
            first = false;
            QRect imgArea = area;
            if (opt.header) {
                QDateTime t0 = QDateTime::fromMSecsSinceEpoch(m.t0);
                QDateTime t = QDateTime::fromMSecsSinceEpoch(m.t);
                QString why = markName(m.why);
                QString left = QStringLiteral("%1   %2 %3")
                                   .arg(e.info.lesson.isEmpty() ? QStringLiteral("Ders") : e.info.lesson,
                                        t.toString(QStringLiteral("dd.MM.yyyy")), dayName(t.date()));
                QString right = QStringLiteral("%1–%2  ·  %3  ·  sayfa %4/%5")
                                    .arg(t0.toString(QStringLiteral("HH:mm")), t.toString(QStringLiteral("HH:mm:ss")), why)
                                    .arg(n)
                                    .arg(e.marks.size());
                p.setFont(headerFont);
                p.setPen(QColor(0x40, 0x40, 0x40));
                QFontMetrics fm(headerFont, &writer);
                QRect hr(area.left(), area.top(), area.width(), fm.height() + fm.height() / 2);
                p.drawText(hr, Qt::AlignLeft | Qt::AlignVCenter, left);
                p.drawText(hr, Qt::AlignRight | Qt::AlignVCenter, right);
                imgArea.setTop(hr.bottom() + fm.height() / 3);
            }
            QSize s = img.size().scaled(imgArea.size(), Qt::KeepAspectRatio);
            QRect target(QPoint(imgArea.left() + (imgArea.width() - s.width()) / 2, imgArea.top()), s);
            p.drawImage(target, img);
            p.setPen(QColor(0xc0, 0xc0, 0xc0));
            p.drawRect(target);
            written++;
        }
    }
    p.end();
    if (pageCount) *pageCount = written;
    return written > 0;
}
