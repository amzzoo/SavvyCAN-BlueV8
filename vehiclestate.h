// BlueV8 issue #4 7552123787; Claude Code. Vehicle State (it replaced the capture scenario box):
// four multi-select dropdown menus, Door, Key, Bus and Engine / Power. Clicking an option checks
// or unchecks it and the checked options are written into the editable Vehicle State box; the box
// can also be typed in, and its final text is the capture's scenario: it names the session folder,
// its ZIP and R2 object (connections/capturenaming.h) and is saved in session.json
// (capture_scenario and vehicle_state). Issue #16: no length limit of its own (all options can be
// checked together, any text typed); only the names shorten it where Windows' limits need.
#ifndef VEHICLESTATE_H
#define VEHICLESTATE_H
#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>

class QAction;
class QComboBox;
class QLineEdit;
class QToolButton;

namespace VehicleState {
struct Group { QString title; QStringList options; };
const QList<Group>& groups();
// Whether the text has the option as one of its words (any letter case).
bool isChecked(const QString& text, const QString& option);
// The text with the option checked or unchecked: the checked options in group and option order,
// then the other words as typed; single spaces between words.
QString toggled(const QString& text, const QString& option, bool checked);
// Issue #22 7783328597: puts the last saved text into the box (the first time it keeps its own) and
// saves every change, so BlueV8 opens with the text it was closed with.
void keep(QLineEdit* box);
// savvycan-cap#4 7814518588: the same for the AFM disabler dropdown below the box: it opens with the
// last choice (its own the first time, or when the saved one is not in its list) and saves each change.
void keepDisabler(QComboBox* box);
}

class VehicleStatePicker : public QWidget
{
    Q_OBJECT
public:
    // The four dropdown buttons in a row; their check marks follow the box's text.
    explicit VehicleStatePicker(QLineEdit* box, QWidget* parent = nullptr);
    QList<QToolButton*> buttons() const { return mButtons; }
    QAction* action(const QString& option) const;

private:
    void choose(QAction* action);
    void sync();
    QLineEdit* mBox;
    QList<QToolButton*> mButtons;
    QList<QAction*> mActions;
};

#endif
