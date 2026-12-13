#pragma once

#include "pcanruntime.h"
#include <QDesktopServices>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QUrl>

namespace PcanDriverPrompt {
inline void download(QWidget *parent)
{
    const QUrl url(QString::fromLatin1(PcanRuntime::driverSetupUrl()));
    if (!QDesktopServices::openUrl(url))
        QMessageBox::warning(parent, QObject::tr("PEAK PCAN Driver"),
                             QObject::tr("Open this download link in your browser:\n%1").arg(url.toString()));
}

// Both checks finish on the GUI thread. Share the dismissal across the main window and Connection.
inline void update(QWidget *parent, const QList<Readiness::Item> &items)
{
    using Readiness::Level;
    static QString shown;
    static QPointer<QMessageBox> prompt;
    const auto *api = Readiness::find(items, QStringLiteral("pcan_runtime"));
    const auto *driver = Readiness::find(items, QStringLiteral("pcan_driver"));
    const auto *problem = api && api->level == Level::ActionRequired ? api :
                          driver && driver->level == Level::ActionRequired ? driver : nullptr;
    if (!problem && !(api && driver && api->level == Level::Ok && driver->level == Level::Ok))
        return;
    if (problem && shown == problem->key) return;
    if (prompt) prompt->close();
    shown = problem ? problem->key : QString();
    if (!problem) return;

    auto *box = new QMessageBox(QMessageBox::Warning, QObject::tr("PEAK PCAN Driver"),
        problem == api ? QObject::tr("The PCAN-Basic API is unavailable.")
                       : QObject::tr("The PEAK device driver is not loaded."),
        QMessageBox::Close, parent);
    prompt = box;
    box->setObjectName(QStringLiteral("pcanDriverPrompt"));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setWindowModality(Qt::NonModal);
    box->setTextFormat(Qt::PlainText);
    box->setInformativeText(QObject::tr("Install the PEAK device driver and PCAN-Basic API, then click Recheck."));
    box->setDetailedText(problem->detail + QLatin1Char('\n') + problem->action);
    auto *button = box->addButton(QObject::tr("Download Driver"), QMessageBox::ActionRole);
    box->setDefaultButton(QMessageBox::Close);
    QObject::connect(button, &QPushButton::clicked, parent, [parent] { download(parent); });
    box->show();
}
}
