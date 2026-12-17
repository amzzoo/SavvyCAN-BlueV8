// BlueV8 issue #4 7552123787; Claude Code. See vehiclestate.h.
#include "vehiclestate.h"
#include <QAction>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QSettings>
#include <QMenu>
#include <QMouseEvent>
#include <QToolButton>

namespace VehicleState {
const QList<Group>& groups()
{
    static const QList<Group> list{
        {QStringLiteral("Door"), {QStringLiteral("DoorLocked"), QStringLiteral("DoorUnlock")}},
        {QStringLiteral("Key"), {QStringLiteral("KeyLock"), QStringLiteral("KeyAcc"), QStringLiteral("KeyRun"),
                                 QStringLiteral("KeyStart")}},
        {QStringLiteral("Bus"), {QStringLiteral("WakeUp"), QStringLiteral("BusSleep"), QStringLiteral("ReadySleep")}},
        {QStringLiteral("Engine / Power"), {QStringLiteral("PowerOff"), QStringLiteral("EngineOff"), QStringLiteral("ColdCrank"),
                                            QStringLiteral("HotCrank"), QStringLiteral("Idle"), QStringLiteral("Running"),
                                            QStringLiteral("AutoStop")}},
    };
    return list;
}

namespace {
QStringList words(const QString& text)
{
    return text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
}
bool isOption(const QString& word)
{
    for (const auto& group : groups())
        for (const auto& option : group.options)
            if (word.compare(option, Qt::CaseInsensitive) == 0) return true;
    return false;
}
}

bool isChecked(const QString& text, const QString& option)
{
    for (const auto& word : words(text))
        if (word.compare(option, Qt::CaseInsensitive) == 0) return true;
    return false;
}

QString toggled(const QString& text, const QString& option, bool checked)
{
    QStringList out;
    for (const auto& group : groups())
        for (const auto& candidate : group.options)
            if (candidate.compare(option, Qt::CaseInsensitive) == 0 ? checked : isChecked(text, candidate)) out << candidate;
    for (const auto& word : words(text))
        if (!isOption(word)) out << word;
    return out.join(QLatin1Char(' '));
}
}

namespace {
// A click checks or unchecks an option and leaves the menu open for the next one (the keyboard
// still selects and closes, as in any menu).
class OptionMenu final : public QMenu
{
public:
    using QMenu::QMenu;

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        mPressed = event->button() == Qt::LeftButton && rect().contains(event->position().toPoint());
        QMenu::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        // Only a click made in the menu: not the release of the press that opened it.
        QAction* action = mPressed && event->button() == Qt::LeftButton ? actionAt(event->position().toPoint()) : nullptr;
        mPressed = false;
        if (!action || !action->isEnabled() || !action->isCheckable()) {
            QMenu::mouseReleaseEvent(event);
            return;
        }
        action->setEnabled(false); // QMenu then neither triggers it nor closes
        QMenu::mouseReleaseEvent(event);
        action->setEnabled(true);
        action->trigger();
    }

private:
    bool mPressed = false;
};
}

void VehicleState::keep(QLineEdit* box)
{
    const QString key = QStringLiteral("Capture/VehicleState");
    if (const QVariant last = QSettings().value(key); last.isValid()) box->setText(last.toString());
    QObject::connect(box, &QLineEdit::textChanged, box, [key](const QString& text) { QSettings().setValue(key, text); });
}

void VehicleState::keepDisabler(QComboBox* box)
{
    const QString key = QStringLiteral("Capture/AfmDisabler");
    if (const int last = box->findText(QSettings().value(key).toString()); last >= 0) box->setCurrentIndex(last);
    QObject::connect(box, &QComboBox::currentTextChanged, box, [key](const QString& text) { QSettings().setValue(key, text); });
}

VehicleStatePicker::VehicleStatePicker(QLineEdit* box, QWidget* parent) : QWidget(parent), mBox(box)
{
    setObjectName(QStringLiteral("vehicleStatePicker"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    for (const auto& group : VehicleState::groups()) {
        auto* button = new QToolButton(this);
        QString name = group.title;
        name.remove(QLatin1Char(' ')).remove(QLatin1Char('/'));
        button->setObjectName(QStringLiteral("vehicleState") + name);
        button->setText(group.title);
        button->setPopupMode(QToolButton::InstantPopup);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* menu = new OptionMenu(button);
        for (const auto& option : group.options) {
            QAction* action = menu->addAction(option);
            action->setCheckable(true);
            action->setData(option);
            connect(action, &QAction::triggered, this, [this, action] { choose(action); });
            mActions << action;
        }
        button->setMenu(menu);
        layout->addWidget(button);
        mButtons << button;
    }
    connect(box, &QLineEdit::textChanged, this, &VehicleStatePicker::sync);
    sync();
}

QAction* VehicleStatePicker::action(const QString& option) const
{
    for (QAction* action : mActions)
        if (action->data().toString() == option) return action;
    return nullptr;
}

void VehicleStatePicker::choose(QAction* action)
{
    // Issue #16: no length limit (the 80-character refusal is gone).
    mBox->setText(VehicleState::toggled(mBox->text(), action->data().toString(), action->isChecked()));
    sync(); // the same text again emits no textChanged
}

void VehicleStatePicker::sync()
{
    const QString text = mBox->text();
    for (QAction* action : mActions) action->setChecked(VehicleState::isChecked(text, action->data().toString()));
}
