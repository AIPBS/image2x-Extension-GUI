#ifndef IMAGE2X_PICTURE_SNAPSHOT_H
#define IMAGE2X_PICTURE_SNAPSHOT_H

#include <QJsonObject>
#include <QString>

class MainWindow;
namespace Ui { class MainWindow; }

// These only copy owner-thread state; they never contact the backend.
QJsonObject pictureWidgetSnapshot(MainWindow *window);
QJsonObject pictureSnapshot(MainWindow *window, const Ui::MainWindow *ui,
                            const QString &kind, int phase, int row, bool reprocess);

#endif
