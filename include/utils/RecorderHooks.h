#ifndef RECORDER_HOOKS_H
#define RECORDER_HOOKS_H

#include <QImage>
#include <QPixmap>
#include <QString>

void recorderInit();
void recorderShutdown();
QString recorderRoot();
void recorderCapture(const QImage &ink, const char *kind);
void recorderCapture(const QPixmap &ink, const char *kind);
const char *recorderKindForPen(int penType, int penStyle);
// incremented whenever the board background picture changes
extern int boardGeneration;

#endif
