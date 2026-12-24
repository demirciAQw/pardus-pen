#ifndef RECORDINGS_WINDOW_H
#define RECORDINGS_WINDOW_H

#include <QString>

// Opens the recordings viewer (maximized). The caller runs app.exec().
int runRecordingsWindow(const QString &root);

#endif
