#include "widgets/RecordingsWindow.h"
#include "utils/Recorder.h"

#include <QApplication>
#include <QWidget>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QSplitter>
#include <QLabel>
#include <QPushButton>
#include <QComboBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTreeWidget>
#include <QListWidget>
#include <QSlider>
#include <QTimer>
#include <QDateEdit>
#include <QFileDialog>
#include <QMessageBox>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QPixmap>
#include <QIcon>
#include <QResizeEvent>
#include <QStackedWidget>
#include <algorithm>
#include <memory>

namespace {

struct WaitCursor {
    WaitCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~WaitCursor() { QApplication::restoreOverrideCursor(); }
};

QString fmtTime(qint64 ms, const char *fmt) {
    return QDateTime::fromMSecsSinceEpoch(ms).toString(QString::fromLatin1(fmt));
}

QString safeName(QString s) {
    if (s.isEmpty()) s = QStringLiteral("ders");
    for (QChar &c : s)
        if (c == QLatin1Char('/') || c == QLatin1Char('\\') || c == QLatin1Char(':'))
            c = QLatin1Char('_');
    return s;
}

class PreviewLabel : public QLabel {
public:
    PreviewLabel() {
        setAlignment(Qt::AlignCenter);
        setMinimumSize(200, 150);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        setStyleSheet(QStringLiteral("background:#444;color:#ddd;"));
    }
    void setImage(const QImage &img) { image = img; refresh(); }
    QImage image;
protected:
    void resizeEvent(QResizeEvent *e) override { QLabel::resizeEvent(e); refresh(); }
private:
    void refresh() {
        if (image.isNull()) { setPixmap(QPixmap()); return; }
        setPixmap(QPixmap::fromImage(image.scaled(size(), Qt::KeepAspectRatio,
                                                  Qt::SmoothTransformation)));
    }
};

class RecordingsWindow : public QWidget {
public:
    explicit RecordingsWindow(const QString &r);

private:
    QString root;
    rec::Timetable tt;
    QList<SessionInfo> sessions;
    std::unique_ptr<SessionReader> reader;
    QList<NotebookMark> marks;

    QLabel *rootLabel;
    QComboBox *filter;
    QTreeWidget *tree;
    QStackedWidget *centerStack;
    QLabel *emptyLabel;
    QListWidget *thumbs;
    PreviewLabel *preview;
    QSlider *slider;
    QLabel *timeLabel;
    QTimer *renderTimer;
    QComboBox *lessonEdit;
    QLineEdit *noteEdit;
    QWidget *sessionPanel;

    QStringList allLessons() const;
    void reload();
    void fillTree();
    void openSession(const QString &dir);
    void fillThumbs();
    void updateTimeLabel();
    void editTimetable();
    void exportSession();
    void exportLesson();
    void savePng();
};

RecordingsWindow::RecordingsWindow(const QString &r) : root(r) {
    setWindowTitle(QStringLiteral("Pardus Kalem Kayıtları"));
    auto *main = new QVBoxLayout(this);

    // top bar
    auto *top = new QHBoxLayout();
    rootLabel = new QLabel();
    rootLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *chooseBtn = new QPushButton(QStringLiteral("Klasör seç"));
    auto *reloadBtn = new QPushButton(QStringLiteral("Yenile"));
    auto *ttBtn = new QPushButton(QStringLiteral("Ders programı"));
    auto *openBtn = new QPushButton(QStringLiteral("Klasörü aç"));
    auto *lessonBtn = new QPushButton(QStringLiteral("Ders defteri oluştur"));
    top->addWidget(rootLabel, 1);
    top->addWidget(chooseBtn);
    top->addWidget(reloadBtn);
    top->addWidget(ttBtn);
    top->addWidget(openBtn);
    top->addWidget(lessonBtn);
    main->addLayout(top);

    auto *split = new QSplitter(Qt::Horizontal);
    main->addWidget(split, 1);

    // left
    auto *left = new QWidget();
    auto *leftL = new QVBoxLayout(left);
    leftL->setContentsMargins(0, 0, 0, 0);
    filter = new QComboBox();
    tree = new QTreeWidget();
    tree->setHeaderHidden(true);
    leftL->addWidget(filter);
    leftL->addWidget(tree, 1);
    split->addWidget(left);

    // center
    centerStack = new QStackedWidget();
    emptyLabel = new QLabel();
    emptyLabel->setAlignment(Qt::AlignCenter);
    emptyLabel->setWordWrap(true);
    centerStack->addWidget(emptyLabel);
    auto *center = new QWidget();
    auto *cl = new QVBoxLayout(center);
    cl->setContentsMargins(0, 0, 0, 0);
    thumbs = new QListWidget();
    thumbs->setViewMode(QListView::IconMode);
    thumbs->setIconSize(QSize(192, 108));
    thumbs->setResizeMode(QListView::Adjust);
    thumbs->setMovement(QListView::Static);
    thumbs->setFlow(QListView::LeftToRight);
    thumbs->setWrapping(false);
    thumbs->setFixedHeight(180);
    cl->addWidget(thumbs);
    preview = new PreviewLabel();
    cl->addWidget(preview, 1);

    auto *tl = new QHBoxLayout();
    auto *prevBtn = new QPushButton(QStringLiteral("◀"));
    auto *nextBtn = new QPushButton(QStringLiteral("▶"));
    slider = new QSlider(Qt::Horizontal);
    slider->setRange(0, 0);
    timeLabel = new QLabel();
    timeLabel->setMinimumWidth(220);
    tl->addWidget(prevBtn);
    tl->addWidget(slider, 1);
    tl->addWidget(nextBtn);
    tl->addWidget(timeLabel);
    cl->addLayout(tl);

    auto *al = new QHBoxLayout();
    auto *addBtn = new QPushButton(QStringLiteral("Bu anı deftere ekle"));
    auto *rmBtn = new QPushButton(QStringLiteral("Sayfayı defterden çıkar"));
    auto *pngBtn = new QPushButton(QStringLiteral("Görüntüyü PNG kaydet"));
    auto *pdfBtn = new QPushButton(QStringLiteral("Bu oturumu PDF olarak kaydet"));
    al->addWidget(addBtn);
    al->addWidget(rmBtn);
    al->addStretch(1);
    al->addWidget(pngBtn);
    al->addWidget(pdfBtn);
    cl->addLayout(al);
    centerStack->addWidget(center);
    split->addWidget(centerStack);

    // right form
    sessionPanel = new QWidget();
    auto *form = new QFormLayout(sessionPanel);
    lessonEdit = new QComboBox();
    lessonEdit->setEditable(true);
    noteEdit = new QLineEdit();
    auto *saveBtn = new QPushButton(QStringLiteral("Kaydet"));
    form->addRow(QStringLiteral("Ders:"), lessonEdit);
    form->addRow(QStringLiteral("Not:"), noteEdit);
    form->addRow(saveBtn);
    split->addWidget(sessionPanel);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 4);
    split->setStretchFactor(2, 1);
    split->setSizes({320, 1300, 300});

    renderTimer = new QTimer(this);
    renderTimer->setSingleShot(true);
    renderTimer->setInterval(30);

    QObject::connect(chooseBtn, &QPushButton::clicked, this, [this]() {
        QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Kayıt klasörünü seç"), root);
        if (!d.isEmpty()) { root = d; reload(); }
    });
    QObject::connect(reloadBtn, &QPushButton::clicked, this, [this]() { reload(); });
    QObject::connect(ttBtn, &QPushButton::clicked, this, [this]() { editTimetable(); });
    QObject::connect(openBtn, &QPushButton::clicked, this, [this]() {
        QDir().mkpath(root);
        QDesktopServices::openUrl(QUrl::fromLocalFile(root));
    });
    QObject::connect(lessonBtn, &QPushButton::clicked, this, [this]() { exportLesson(); });
    QObject::connect(filter, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                     [this](int) { fillTree(); });
    QObject::connect(tree, &QTreeWidget::currentItemChanged, this,
                     [this](QTreeWidgetItem *cur, QTreeWidgetItem *) {
        if (!cur) return;
        QString d = cur->data(0, Qt::UserRole).toString();
        if (!d.isEmpty() && (!reader || reader->dir != d)) openSession(d);
    });
    QObject::connect(thumbs, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!reader || row < 0 || row >= marks.size()) return;
        const NotebookMark &m = marks[row];
        preview->setImage(reader->pageImage(m));
        if (m.index >= 0) {
            slider->blockSignals(true);
            slider->setValue(m.index);
            slider->blockSignals(false);
            updateTimeLabel();
        }
    });
    QObject::connect(slider, &QSlider::valueChanged, this, [this](int) {
        updateTimeLabel();
        renderTimer->start();
    });
    QObject::connect(renderTimer, &QTimer::timeout, this, [this]() {
        if (!reader || reader->events.isEmpty()) return;
        preview->setImage(reader->boardAt(slider->value()));
    });
    QObject::connect(prevBtn, &QPushButton::clicked, this, [this]() { slider->setValue(slider->value() - 1); });
    QObject::connect(nextBtn, &QPushButton::clicked, this, [this]() { slider->setValue(slider->value() + 1); });
    QObject::connect(addBtn, &QPushButton::clicked, this, [this]() {
        if (!reader || reader->events.isEmpty()) return;
        qint64 seq = reader->events[slider->value()].seq;
        reader->manual.insert(seq);
        reader->hidden.remove(seq);
        reader->saveMarks();
        fillThumbs();
    });
    QObject::connect(rmBtn, &QPushButton::clicked, this, [this]() {
        int row = thumbs->currentRow();
        if (!reader || row < 0 || row >= marks.size()) return;
        qint64 seq = marks[row].seq;
        reader->hidden.insert(seq);
        reader->manual.remove(seq);
        reader->saveMarks();
        fillThumbs();
    });
    QObject::connect(pngBtn, &QPushButton::clicked, this, [this]() { savePng(); });
    QObject::connect(pdfBtn, &QPushButton::clicked, this, [this]() { exportSession(); });
    QObject::connect(saveBtn, &QPushButton::clicked, this, [this]() {
        if (!reader) return;
        if (!reader->saveLabel(lessonEdit->currentText().trimmed(), noteEdit->text())) {
            QMessageBox::warning(this, windowTitle(), QStringLiteral("Etiket kaydedilemedi."));
            return;
        }
        QString d = reader->dir;
        reload();
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->data(0, Qt::UserRole).toString() == d) { tree->setCurrentItem(*it); break; }
    });

    reload();
}

QStringList RecordingsWindow::allLessons() const {
    QStringList l = tt.allLessons();
    for (const SessionInfo &s : sessions)
        if (!s.lesson.isEmpty()) l << s.lesson;
    l.removeDuplicates();
    l.sort(Qt::CaseInsensitive);
    return l;
}

void RecordingsWindow::reload() {
    WaitCursor wc;
    rootLabel->setText(QStringLiteral("Kayıt klasörü: ") + root);
    tt = rec::Timetable();
    tt.load(rec::timetablePath(root));
    sessions = listSessions(root, tt);
    QString cur = filter->currentText();
    QStringList lessons = allLessons();
    filter->blockSignals(true);
    filter->clear();
    filter->addItem(QStringLiteral("Tüm dersler"));
    filter->addItems(lessons);
    int i = filter->findText(cur);
    filter->setCurrentIndex(i < 0 ? 0 : i);
    filter->blockSignals(false);
    QString le = lessonEdit->currentText();
    lessonEdit->clear();
    lessonEdit->addItems(lessons);
    lessonEdit->setEditText(le);
    emptyLabel->setText(QStringLiteral(
        "Henüz kayıt yok.\n\nPardus Kalem ile tahtaya yazıp çizdiğinizde dersleriniz "
        "otomatik olarak kaydedilir ve burada görünür.\n\nKayıt klasörü: ") + root);
    fillTree();
}

void RecordingsWindow::fillTree() {
    QString keep = reader ? reader->dir : QString();
    tree->blockSignals(true);
    tree->clear();
    QString f = filter->currentIndex() > 0 ? filter->currentText() : QString();
    QMap<QDate, QTreeWidgetItem *> days;
    QTreeWidgetItem *select = nullptr;
    for (const SessionInfo &s : sessions) {
        if (!f.isEmpty() && s.lesson != f) continue;
        QDateTime st = QDateTime::fromMSecsSinceEpoch(s.start);
        QDate d = st.date();
        QTreeWidgetItem *day = days.value(d, nullptr);
        if (!day) {
            day = new QTreeWidgetItem(tree);
            day->setText(0, d.toString(QStringLiteral("dd.MM.yyyy")) + QLatin1Char(' ') + rec::dayName(d));
            QFont fn = day->font(0);
            fn.setBold(true);
            day->setFont(0, fn);
            day->setExpanded(true);
            days.insert(d, day);
        }
        auto *it = new QTreeWidgetItem(day);
        QString lesson = s.lesson.isEmpty() ? QStringLiteral("(ders adı yok)") : s.lesson;
        it->setText(0, QStringLiteral("%1–%2 · %3 · %4 değişiklik")
                    .arg(fmtTime(s.start, "HH:mm"), fmtTime(s.end, "HH:mm"), lesson)
                    .arg(s.events));
        QString tip = rec::formatDuration(s.end - s.start);
        if (!s.note.isEmpty()) tip += QStringLiteral("\n") + s.note;
        it->setToolTip(0, tip);
        it->setData(0, Qt::UserRole, s.dir);
        if (s.dir == keep) select = it;
    }
    tree->blockSignals(false);
    centerStack->setCurrentIndex(sessions.isEmpty() ? 0 : 1);
    sessionPanel->setEnabled(!sessions.isEmpty());
    if (select) {
        tree->blockSignals(true);
        tree->setCurrentItem(select);
        tree->blockSignals(false);
    } else if (tree->topLevelItemCount() > 0 && tree->topLevelItem(0)->childCount() > 0) {
        tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    }
}

void RecordingsWindow::openSession(const QString &dir) {
    WaitCursor wc;
    reader.reset(new SessionReader());
    if (!reader->open(dir)) {
        reader.reset();
        thumbs->clear();
        marks.clear();
        preview->setImage(QImage());
        preview->setText(QStringLiteral("Oturum açılamadı."));
        return;
    }
    lessonEdit->setEditText(reader->info.lesson);
    noteEdit->setText(reader->info.note);
    slider->blockSignals(true);
    slider->setRange(0, std::max(0, int(reader->events.size()) - 1));
    slider->setValue(slider->maximum());
    slider->blockSignals(false);
    updateTimeLabel();
    fillThumbs();
    if (marks.isEmpty()) {
        if (!reader->events.isEmpty()) preview->setImage(reader->boardAt(slider->value()));
        else { preview->setImage(QImage()); preview->setText(QStringLiteral("Bu oturumda çizim yok.")); }
    }
}

void RecordingsWindow::fillThumbs() {
    thumbs->blockSignals(true);
    thumbs->clear();
    marks.clear();
    thumbs->blockSignals(false);
    if (!reader) return;
    WaitCursor wc;
    marks = reader->notebook();
    thumbs->blockSignals(true);
    for (const NotebookMark &m : marks) {
        QImage img = reader->pageImage(m);
        QPixmap px = img.isNull() ? QPixmap() :
            QPixmap::fromImage(img.scaled(thumbs->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        auto *it = new QListWidgetItem(QIcon(px),
            QStringLiteral("%1 · %2").arg(fmtTime(m.t, "HH:mm:ss"), rec::markName(m.why)));
        thumbs->addItem(it);
    }
    thumbs->blockSignals(false);
    if (!marks.isEmpty()) thumbs->setCurrentRow(0);
}

void RecordingsWindow::updateTimeLabel() {
    if (!reader || reader->events.isEmpty()) { timeLabel->clear(); return; }
    int i = std::min(std::max(slider->value(), 0), int(reader->events.size()) - 1);
    const RecEvent &e = reader->events[i];
    timeLabel->setText(QStringLiteral("%1 · %2 · Sayfa %3")
                       .arg(fmtTime(e.t, "HH:mm:ss"), rec::kindName(e.kind))
                       .arg(e.page + 1));
}

void RecordingsWindow::editTimetable() {
    QString path = rec::timetablePath(root);
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Ders programı"));
    dlg.resize(600, 500);
    auto *l = new QVBoxLayout(&dlg);
    l->addWidget(new QLabel(QStringLiteral("Dosya: ") + path));
    auto *ed = new QPlainTextEdit();
    QFile f(path);
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        ed->setPlainText(QString::fromUtf8(f.readAll()));
        f.close();
    } else {
        ed->setPlainText(rec::Timetable::templateText());
    }
    l->addWidget(ed, 1);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    bb->button(QDialogButtonBox::Save)->setText(QStringLiteral("Kaydet"));
    bb->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("İptal"));
    l->addWidget(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Ders programı kaydedilemedi:\n") + path);
        return;
    }
    out.write(ed->toPlainText().toUtf8());
    out.close();
    reload();
}

static void runExport(QWidget *parent, const QStringList &dirs, const QString &path,
                      const QString &title) {
    NotebookExportOptions opt;
    opt.title = title;
    QString err;
    int pages = 0;
    bool ok;
    {
        WaitCursor wc;
        ok = exportNotebookPdf(dirs, path, opt, &err, &pages);
    }
    if (ok)
        QMessageBox::information(parent, parent->windowTitle(),
            QStringLiteral("PDF kaydedildi (%1 sayfa):\n%2").arg(pages).arg(path));
    else
        QMessageBox::warning(parent, parent->windowTitle(),
            QStringLiteral("PDF oluşturulamadı.\n") + err);
}

void RecordingsWindow::exportSession() {
    if (!reader) return;
    QString lesson = reader->info.lesson;
    QString name = safeName(lesson) + QLatin1Char('_') + fmtTime(reader->info.start, "yyyy-MM-dd_HH-mm") + QStringLiteral(".pdf");
    QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("PDF olarak kaydet"),
                                                QDir(docs).filePath(name), QStringLiteral("PDF (*.pdf)"));
    if (path.isEmpty()) return;
    runExport(this, QStringList{reader->dir}, path, lesson);
}

void RecordingsWindow::exportLesson() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Ders defteri oluştur"));
    auto *form = new QFormLayout(&dlg);
    auto *lc = new QComboBox();
    lc->addItems(allLessons());
    if (reader && !reader->info.lesson.isEmpty()) lc->setCurrentText(reader->info.lesson);
    auto *from = new QDateEdit(QDate::currentDate().addDays(-30));
    auto *to = new QDateEdit(QDate::currentDate());
    from->setCalendarPopup(true);
    to->setCalendarPopup(true);
    from->setDisplayFormat(QStringLiteral("dd.MM.yyyy"));
    to->setDisplayFormat(QStringLiteral("dd.MM.yyyy"));
    form->addRow(QStringLiteral("Ders:"), lc);
    form->addRow(QStringLiteral("Başlangıç:"), from);
    form->addRow(QStringLiteral("Bitiş:"), to);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    bb->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Oluştur"));
    bb->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("İptal"));
    form->addRow(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return;
    QString lesson = lc->currentText();
    QList<SessionInfo> sel;
    for (const SessionInfo &s : sessions) {
        QDate d = QDateTime::fromMSecsSinceEpoch(s.start).date();
        if (s.lesson == lesson && d >= from->date() && d <= to->date()) sel << s;
    }
    if (sel.isEmpty()) {
        QMessageBox::information(this, windowTitle(), QStringLiteral("Seçilen aralıkta bu derse ait kayıt yok."));
        return;
    }
    std::sort(sel.begin(), sel.end(), [](const SessionInfo &a, const SessionInfo &b) { return a.start < b.start; });
    QStringList dirs;
    for (const SessionInfo &s : sel) dirs << s.dir;
    QString name = safeName(lesson) + QLatin1Char('_') + from->date().toString(QStringLiteral("yyyy-MM-dd"))
                   + QLatin1Char('_') + to->date().toString(QStringLiteral("yyyy-MM-dd")) + QStringLiteral(".pdf");
    QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Ders defterini kaydet"),
                                                QDir(docs).filePath(name), QStringLiteral("PDF (*.pdf)"));
    if (path.isEmpty()) return;
    runExport(this, dirs, path, lesson);
}

void RecordingsWindow::savePng() {
    if (preview->image.isNull()) return;
    QString base = reader ? safeName(reader->info.lesson) + QLatin1Char('_') : QString();
    QString name = base + QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")) + QStringLiteral(".png");
    QString pics = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Görüntüyü kaydet"),
                                                QDir(pics).filePath(name), QStringLiteral("PNG (*.png)"));
    if (path.isEmpty()) return;
    if (!preview->image.save(path, "PNG"))
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Görüntü kaydedilemedi."));
}

} // namespace

int runRecordingsWindow(const QString &root) {
    auto *w = new RecordingsWindow(root.isEmpty() ? rec::defaultRoot() : root);
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->showMaximized();
    return 0;
}
