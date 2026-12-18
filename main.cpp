#include "mainwindow.h"
#include "appupdate.h"
#include <QApplication>
#include <QKeyEvent>
#include <QTranslator>
#include <QLocale>
#include <QDebug>
#include <QDir>
#include <QMessageBox>
#include <QProcess>

class SavvyCANApplication : public QApplication
{
public:
    MainWindow *mainWindow;
    
    SavvyCANApplication(int &argc, char **argv) : QApplication(argc, argv)
    {
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::FileOpen)
        {
            QFileOpenEvent *openEvent = static_cast<QFileOpenEvent *>(event);
            mainWindow->handleDroppedFile(openEvent->file());
        }

        return QApplication::event(event);
    }

    bool notify(QObject *receiver, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress)
        {
            QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent->matches(QKeySequence::Close))
            {
                QWidget *active = QApplication::activeWindow();
                if (active)
                {
                    active->close();
                    return true;
                }
            }
        }
        return QApplication::notify(receiver, event);
    }
};

int main(int argc, char *argv[])
{
#ifdef QT_DEBUG
    //uncomment for verbose debug data in application output
    //qputenv("QT_FATAL_WARNINGS", "1");
    //qSetMessagePattern("Type: %{type}\nProduct Name: %{appname}\nFile: %{file}\nLine: %{line}\nMethod: %{function}\nThreadID: %{threadid}\nThreadPtr: %{qthreadptr}\nMessage: %{message}");
#endif

    QLoggingCategory::setFilterRules("qt.canbus=true");

    SavvyCANApplication a(argc, argv);

    //Add a local path for Qt extensions, to allow for per-application extensions.
    a.addLibraryPath("plugins");

    //These things are used by QSettings to set up setting storage
    a.setOrganizationName("EVTV");
    a.setApplicationName("SavvyCAN");
    a.setOrganizationDomain("evtv.me");

    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings settings;

    QString localeString = settings.value("Main/Language").toString();
    if (localeString.isEmpty()) {
        QLocale sysLocale = QLocale::system();
        localeString = sysLocale.name();
        settings.setValue("Main/Language", localeString);
    }

    QTranslator translator;
    QLocale locale(localeString);
    QString lang = locale.name();
    QString shortLang = locale.name().left(2);

    if (QString translationDir = QCoreApplication::applicationDirPath() + "/translations"; !translator.load("SavvyCAN_" + lang, translationDir)) {
        translator.load("SavvyCAN_" + shortLang, translationDir);
    }
    a.installTranslator(&translator);

    qInfo() << "Locale Value is:" << locale.name();

    a.mainWindow = new MainWindow();

    int fontSize = settings.value("Main/FontSize", 9).toUInt();
    QFont sysFont = QFont(); //get default font
    sysFont.setPointSize(fontSize);
    a.setFont(sysFont);

    qDebug() << "Config file path:" << settings.fileName();

    a.mainWindow->show();
    a.mainWindow->checkForUpdate(); // savvycan-cap#7: asynchronous; shows something only for a newer installer

    int retCode = a.exec();

    // savvycan-cap#7: File > Restart (this program again) or a verified update (the installer), once
    // the close has ended the session and the main window has released everything.
    const MainWindow::StartAfterExit next = a.mainWindow->startAfterExit();
    delete a.mainWindow; a.mainWindow = NULL;
    if (!next.program.isEmpty()) {
        settings.sync();
        // Review L2: the installer is checked once more just before it starts (it waited in the
        // temporary folder since it was verified); one that no longer matches is removed, not started.
        const QString changed = next.sha256.isEmpty() ? QString() : AppUpdate::checkBeforeStart(next.program, next.sha256);
        if (!changed.isEmpty())
            QMessageBox::warning(nullptr, QStringLiteral("BlueV8"), QObject::tr("The update was not installed.\n\n%1").arg(changed));
        else if (!QProcess::startDetached(next.program, next.arguments))
            QMessageBox::warning(nullptr, QStringLiteral("BlueV8"),
                QObject::tr("Could not start %1").arg(QDir::toNativeSeparators(next.program)));
    }

    return retCode;
}
