// BlueV8 issue #4 7552123787; Claude Code. Vehicle State (it replaced the capture scenario box):
// four multi-select dropdown menus, Door, Key, Bus and Engine / Power. Clicking an option checks
// or unchecks it and the checked options are written into the editable Vehicle State box; the box
// can also be typed in, and its final text is the capture's scenario: it names the session folder,
// its ZIP and R2 object (connections/capturenaming.h) and is saved in session.json
// (capture_scenario and vehicle_state).
#ifndef VEHICLESTATE_H
#define VEHICLESTATE_H
#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>

class QAction;
class QLineEdit;
class QToolButton;

namespace VehicleState {
struct Group { QString title; QStringList options; };
const QList<Group>& groups();
// The capture refuses a scenario longer than this (PCANBasicConnection::startCapture); the box
// takes no more. It keeps the folder name and the TRC paths short.
constexpr int maxLength = 80;
// Whether the text has the option as one of its words (any letter case).
bool isChecked(const QString& text, const QString& option);
// The text with the option checked or unchecked: the checked options in group and option order,
// then the other words as typed; single spaces between words.
QString toggled(const QString& text, const QString& option, bool checked);
}

class VehicleStatePicker : public QWidget
{
    Q_OBJECT
public:
    // The four dropdown buttons in a row; their check marks follow the box's text.
    explicit VehicleStatePicker(QLineEdit* box, QWidget* parent = nullptr);
    QList<QToolButton*> buttons() const { return mButtons; }
    QAction* action(const QString& option) const;

signals:
    // An option was not checked: the box text would pass maxLength. Also shown as a tool tip.
    void refused(const QString& why);

private:
    void choose(QAction* action);
    void sync();
    QLineEdit* mBox;
    QList<QToolButton*> mButtons;
    QList<QAction*> mActions;
};

#endif
