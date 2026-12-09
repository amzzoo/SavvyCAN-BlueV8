// BlueV8 issue #4 7533130257; Claude Code. File > BlueV8 Settings: the one window for BlueV8's own
// long-term settings. Accounts and keys: the GitHub account and the R2 upload key, in the same place.
// Capture: the capture folder. Send and diagnostics: the send-session, AFM run/download and diagnostic
// parameters. The existing settings code does the work (GitHubAccountDialog and R2SettingsDialog are
// shown inside it; the folder is changed by the readiness panel's own check; the parameters use their
// QSettings keys and load/save); nothing is copied. BlueV8's older entries (R2 Upload Settings, the
// send window's advanced settings, the capture folder's Change...) open this window; SavvyCAN's own
// File > GitHub Account... and the GitHub windows' account button stay as they are.
//
// Saving: a field left empty keeps what is saved (and without a saved value the built-in key or the
// default stays in use); only typed values change. The parameters are checked before anything is
// saved: a value that is not a whole number in range is refused with its range, never cut to fit,
// and an empty field is never read as 0. The R2 key is replaced only by a complete pair, never by
// half of one or by leaving it empty; saved keys are never shown. The explicit Clear saved key, Sign
// out and Restore defaults stay. SavvyCAN's own Preferences are unchanged.
#ifndef BLUEV8SETTINGSDIALOG_H
#define BLUEV8SETTINGSDIALOG_H

#include <QDialog>
#include <QList>
#include <QString>
#include <functional>

class QCheckBox;
class GitHubAccountDialog;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class R2SettingsDialog;

class BlueV8SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    enum class Page { Accounts, Capture, Send };
    explicit BlueV8SettingsDialog(Page page = Page::Accounts, QWidget* parent = nullptr);

    // The one window, shown (or raised) on page. Every BlueV8 settings entry calls this.
    static BlueV8SettingsDialog* showShared(QWidget* parent, Page page);
    // Set by the main window: the readiness panel's folder change (its lock and folder check).
    static std::function<void()> changeCaptureFolder;

    void showPage(Page page);
    bool saveAll();         // Save: false (status says why) when nothing was saved
    void restoreDefaults(); // puts each parameter's default in its field; Save applies them
    QString statusText() const;
    R2SettingsDialog* r2Settings() const { return mR2; }

signals:
    void saved();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Number
    {
        QString key;     // QSettings key, as the settings' own load() reads it
        QString label;
        int minimum, maximum, defaultValue;
        QString unit;
        QLineEdit* edit;
        std::function<int()> current; // the value in use: the settings' own load()
        Page page;
    };
    // Issue #4 7535146172 part 2: an on/off setting. The box shows the value in use; Save writes
    // it only when it differs; Restore defaults sets the default.
    struct Toggle
    {
        QString key, label;
        bool defaultValue;
        QCheckBox* box;
        std::function<bool()> current;
    };
    void addNumber(QWidget* page, QFormLayout* form, const char* name, const QString& key, const QString& label,
                   int minimum, int maximum, int defaultValue, const QString& unit, const QString& help,
                   std::function<int()> current, Page tab = Page::Send);
    void addToggle(QWidget* page, QFormLayout* form, const char* name, const QString& key, const QString& label,
                   bool defaultValue, const QString& help, std::function<bool()> current);
    void refreshCurrent();
    void embed(QDialog* dialog);

    QTabWidget* mPages;
    GitHubAccountDialog* mGitHub;
    R2SettingsDialog* mR2;
    QLabel *mFolder, *mStatus;
    QPushButton* mChangeFolder;
    QList<Number> mNumbers;
    QList<Toggle> mToggles;
};

#endif // BLUEV8SETTINGSDIALOG_H
