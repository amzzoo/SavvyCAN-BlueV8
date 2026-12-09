// BlueV8 issue #4 7533130257; Claude Code. File > BlueV8 Settings: the one window for BlueV8's own
// long-term settings. Accounts and keys: the GitHub account and the R2 upload key, in the same place.
// Capture: the capture folder and (issue #15 item 7) the main window's display. Send and
// diagnostics: the send-session, AFM run/download and diagnostic parameters. The existing settings
// code does the work (GitHubAccountDialog and R2SettingsDialog are shown inside it; the folder is changed by the readiness panel's own check; the parameters use their
// QSettings keys and load/save); nothing is copied. BlueV8's older entries (R2 Upload Settings, the
// send window's advanced settings, the capture folder's Change...) open this window; SavvyCAN's own
// File > GitHub Account... and the GitHub windows' account button stay as they are.
//
// Saving: a field left empty keeps what is saved (and without a saved value the built-in key or the
// default stays in use); only typed values change. Issue #4 7552123787: while a typed value is not
// allowed, red text beside its field says what is (the range); on Save each field is taken on its
// own: an allowed value is saved, one that is not keeps the value in use (never cut to fit, an empty
// field never read as 0) and does not stop the other fields from being saved. The R2 key is replaced
// only by a complete pair, never by half of one or by leaving it empty; saved keys are never shown.
// The explicit Clear saved key, Sign out and Restore defaults stay. SavvyCAN's own Preferences are
// unchanged.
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
    // Set by the main window, called after each Save: it applies the display values (issue #15 item 7).
    static std::function<void()> displaySaved;

    void showPage(Page page);
    bool saveAll();         // Save: false (status says which) when a typed value was not allowed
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
        QLabel* problem; // red, beside the field, while its text is not allowed (7552123787)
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
    QString allowed(const Number& n) const;                            // "16 to 1000000", "at least 1"
    QString problem(const Number& n, const QString& text, int* value) const; // empty when allowed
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
