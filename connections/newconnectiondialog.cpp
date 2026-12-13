#include <QCanBus>
#include "newconnectiondialog.h"
#include "ui_newconnectiondialog.h"
#include "picoflexray.h"
#include <QDesktopServices>
#include <QLabel>
#include <QUrl>
#include <QThread>
#include <memory>
#ifdef BLUEV8_NATIVE_PCAN
#include "pcandriverprompt.h"
#endif

NewConnectionDialog::NewConnectionDialog(QVector<QString>* gvretips, QVector<QString>* kayakhosts, QWidget *parent) :
    QDialog(parent),
    ui(new Ui::NewConnectionDialog),
    remoteDeviceIPGVRET(gvretips),
    remoteBusKayak(kayakhosts)
{
    ui->setupUi(this);
    if (isSerialBusAvailable())
    {
        ui->rbSocketCAN->setEnabled(true);
    }
    else
    {
        ui->rbSocketCAN->setEnabled(false);
        QString errorString;
        const QList<QCanBusDeviceInfo> devices = QCanBus::instance()->availableDevices(QStringLiteral("socketcan"), &errorString);
        if (!errorString.isEmpty()) ui->rbSocketCAN->setToolTip(errorString);
    }


    connect(ui->rbGVRET, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbSocketCAN, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbRemote, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbKayak, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbMQTT, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbLawicel, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbCANserver, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbCanlogserver, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    connect(ui->rbPicoFlexRay, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    if (!PicoFlexRay::isAvailable())
    {
        ui->rbPicoFlexRay->setEnabled(false);
        ui->rbPicoFlexRay->setToolTip(tr("This SavvyCAN was built without libusb"));
    }

    connect(ui->cbDeviceType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &NewConnectionDialog::handleDeviceTypeChanged);
    connect(ui->btnOK, &QPushButton::clicked, this, &NewConnectionDialog::handleCreateButton);

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    connect(ui->rbPCANBasic, &QAbstractButton::clicked, this, &NewConnectionDialog::handleConnTypeChanged);
    // Issue #2: dependency/device state is shown as soon as PCAN-Basic is selected.
    mPcanStatus = new QLabel(this);
    mPcanStatus->setObjectName(QStringLiteral("lblPcanCheck"));
    mPcanStatus->setWordWrap(true);
    mPcanStatus->setTextFormat(Qt::RichText);
    mPcanStatus->setTextInteractionFlags(Qt::TextBrowserInteraction);
    mPcanStatus->setOpenExternalLinks(false);
    mPcanStatus->setHidden(true);
    connect(mPcanStatus, &QLabel::linkActivated, this, [this](const QString& link) {
        if (link == QLatin1String("recheck")) checkPcan(true);
        else QDesktopServices::openUrl(QUrl(link));
    });
    ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->btnOK), mPcanStatus);
#ifdef BLUEV8_NATIVE_PCAN
    ui->rbPCANBasic->setChecked(true);
#else
    ui->rbPCANBasic->setEnabled(false);
    ui->rbPCANBasic->setToolTip(tr("Requires a Windows x64 build with the PCAN-Basic SDK"));
#endif
    handleConnTypeChanged();

    qDebug() << "Was passed " << remoteDeviceIPGVRET->count() << " remote GVRET IPs";
    qDebug() << "Was passed " << remoteBusKayak->count() << " remote Kayak Busses";
}

NewConnectionDialog::~NewConnectionDialog()
{
    delete ui;
}

void NewConnectionDialog::handleCreateButton()
{
    accept();
}

void NewConnectionDialog::handleConnTypeChanged()
{
    ui->cbPort->setEditable(true);
    mPcanStatus->setHidden(true);
    mPcanBlocks = false;
    ui->btnOK->setText(tr("Create New Connection"));
    if (ui->rbPCANBasic->isChecked()) selectPCANBasic();
    if (ui->rbGVRET->isChecked()) selectSerial();
    if (ui->rbSocketCAN->isChecked()) selectSocketCan();
    if (ui->rbLawicel->isChecked()) selectLawicel();
    if (ui->rbRemote->isChecked()) selectRemote();
    if (ui->rbKayak->isChecked()) selectKayak();
    if (ui->rbMQTT->isChecked()) selectMQTT();
    if (ui->rbCANserver->isChecked()) selectCANserver();
    if (ui->rbCanlogserver->isChecked()) selectCANlogserver();
    if (ui->rbPicoFlexRay->isChecked()) selectPicoFlexRay();
}

void NewConnectionDialog::handleDeviceTypeChanged()
{

    ui->cbPort->clear();
    canDevices = QCanBus::instance()->availableDevices(ui->cbDeviceType->currentText());

    for (int i = 0; i < canDevices.count(); i++)
        ui->cbPort->addItem(canDevices[i].name());
}

void NewConnectionDialog::selectLawicel()
{
    ui->lPort->setText("Serial Port:");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);

    ui->cbCANSpeed->setHidden(false);
    ui->cbSerialSpeed->setHidden(false);
    ui->lblCANSpeed->setHidden(false);
    ui->lblSerialSpeed->setHidden(false);
    ui->cbCanFd->setHidden(false);
    ui->cbDataRate->setHidden(false);
    ui->lblDataRate->setHidden(false);

    ui->cbPort->clear();
    ports = QSerialPortInfo::availablePorts();

    for (int i = 0; i < ports.count(); i++)
        ui->cbPort->addItem(ports[i].portName());

    fillBusSpeedLists();
    if (ui->cbSerialSpeed->count() == 0)
    {
        ui->cbSerialSpeed->addItem("115200");
        ui->cbSerialSpeed->addItem("150000");
        ui->cbSerialSpeed->addItem("250000");
        ui->cbSerialSpeed->addItem("500000");
        ui->cbSerialSpeed->addItem("1000000");
        ui->cbSerialSpeed->addItem("2000000");
        ui->cbSerialSpeed->addItem("3000000");
    }

}

void NewConnectionDialog::selectPCANBasic()
{
    selectSerial();
    ui->lPort->setText(tr("PCAN-USB channel (listen-only, Classic CAN):"));
    ui->cbPort->clear();
    ui->cbPort->addItem("PCAN_USBBUS1");
    ui->cbPort->setEditable(false);
    ui->cbCANSpeed->setHidden(false);
    ui->lblCANSpeed->setHidden(false);
    ui->cbCanFd->setChecked(false);
    fillBusSpeedLists();
    checkPcan(false);
}

QString NewConnectionDialog::pcanCheckText() const
{
    return mPcanStatus->isHidden() ? QString() : mPcanStatus->text();
}

void NewConnectionDialog::checkPcan(bool refresh)
{
    mPcanStatus->setHidden(false);
    mPcanStatus->setText(tr("Checking PCAN-Basic runtime, PEAK driver and adapter…"));
#ifdef BLUEV8_NATIVE_PCAN
    ++mPcanChecks;
    // Read-only and off the GUI thread: a slow driver never freezes the dialog.
    auto result = std::make_shared<QList<Readiness::Item>>();
    QThread* thread = QThread::create([result, refresh] { *result = PcanRuntime::check(refresh); });
    connect(thread, &QThread::finished, this, [this, result] {
        --mPcanChecks;
        if (!ui->rbPCANBasic->isChecked()) return;
        QString text;
        bool dependency = false, device = false;
        for (const auto& item : *result) {
            const char* color = item.level == Readiness::Level::ActionRequired ? "#b00020" :
                                item.level >= Readiness::Level::Warning ? "#a06000" :
                                item.level == Readiness::Level::Ok ? "#1b7a1b" : "#555555";
            text += QStringLiteral("<b style='color:%1'>%2</b> %3: %4").arg(QLatin1String(color),
                Readiness::levelText(item.level).toHtmlEscaped(), item.title.toHtmlEscaped(), item.detail.toHtmlEscaped());
            if (!item.action.isEmpty()) text += QStringLiteral("<br><i>%1</i>").arg(item.action.toHtmlEscaped());
            text += QStringLiteral("<br>");
            if (item.level == Readiness::Level::ActionRequired) dependency = true;
            else if (PcanRuntime::blocksStart(item)) device = true;
        }
        if (dependency)
            text.prepend(tr("<b style='color:#b00020'>Dependency missing: capture cannot start until this is fixed.</b><br>"));
        else if (device)
            text.prepend(tr("<b style='color:#a06000'>Device not ready: the connection can be saved, capture cannot start yet.</b><br>"));
        text += QStringLiteral("<a href='%1'>PEAK Device Driver Setup</a> · <a href='recheck'>%2</a>")
                    .arg(QLatin1String(PcanRuntime::driverSetupUrl()), tr("Recheck"));
        mPcanStatus->setText(text);
        mPcanBlocks = dependency || device;
        ui->btnOK->setText(dependency ? tr("Create Connection (dependency missing)")
                         : device ? tr("Create Connection (device not detected)")
                                  : tr("Create New Connection"));
        if (isVisible()) PcanDriverPrompt::update(this, *result);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
#else
    Q_UNUSED(refresh);
    mPcanStatus->setText(tr("PCAN-Basic is only available in the Windows x64 build."));
#endif
}

void NewConnectionDialog::selectSerial()
{
    ui->lPort->setText("Serial Port:");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
    ports = QSerialPortInfo::availablePorts();

    for (int i = 0; i < ports.count(); i++)
        ui->cbPort->addItem(ports[i].portName());
}

void NewConnectionDialog::selectSocketCan()
{
    ui->lPort->setText("Port:");
    ui->lblDeviceType->setHidden(false);
    ui->cbDeviceType->setHidden(false);
    //CAN speed, CAN FD and the CAN FD data rate are passed to the QtSerialBus driver. Drivers that can't set
    //bit rates themselves (e.g. socketcan, configured with "ip link") ignore the speeds but still need CAN FD
    //enabled to receive and send CAN FD frames.
    ui->cbCANSpeed->setHidden(false);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(false);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(false);
    ui->cbDataRate->setHidden(false);
    ui->lblDataRate->setHidden(false);
    fillBusSpeedLists();

    ui->cbDeviceType->clear();
    QStringList plugins;
    plugins = QCanBus::instance()->plugins();
    for (int i = 0; i < plugins.count(); i++)
        ui->cbDeviceType->addItem(plugins[i]);

}

void NewConnectionDialog::selectRemote()
{
    ui->lPort->setText("IP Address:");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
    foreach(QString pName, *remoteDeviceIPGVRET)
    {
        ui->cbPort->addItem(pName);
    }
}

void NewConnectionDialog::selectKayak()
{
    ui->lPort->setText("Available Bus(<bus,...>@can://<ip>:<port>):");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
    foreach(QString pName, *remoteBusKayak)
    {
        ui->cbPort->addItem(pName);
    }
}

void NewConnectionDialog::selectMQTT()
{
    ui->lPort->setText("Topic Name:");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
}

void NewConnectionDialog::selectCANserver()
{
    ui->lPort->setText("CANserver IP Address:");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
}

void NewConnectionDialog::selectCANlogserver()
{
    ui->lPort->setText("CANlogserver IP Address:");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
}

void NewConnectionDialog::selectPicoFlexRay()
{
    ui->lPort->setText("Device serial number (empty: first one found):");

    ui->lblDeviceType->setHidden(true);
    ui->cbDeviceType->setHidden(true);
    ui->cbCANSpeed->setHidden(true);
    ui->cbSerialSpeed->setHidden(true);
    ui->lblCANSpeed->setHidden(true);
    ui->lblSerialSpeed->setHidden(true);
    ui->cbCanFd->setHidden(true);
    ui->cbDataRate->setHidden(true);
    ui->lblDataRate->setHidden(true);

    ui->cbPort->clear();
    ui->cbPort->addItems(PicoFlexRay::availableDevices());
}

void NewConnectionDialog::setPortName(CANCon::type pType, QString pPortName, QString pDriver)
{

    switch(pType)
    {
        case CANCon::GVRET_SERIAL:
            ui->rbGVRET->setChecked(true);
            break;
        case CANCon::SERIALBUS:
            ui->rbSocketCAN->setChecked(true);
            break;
        case CANCon::REMOTE:
            ui->rbRemote->setChecked(true);
            break;
        case CANCon::KAYAK:
            ui->rbKayak->setChecked(true);
            break;
        case CANCon::MQTT:
            ui->rbMQTT->setChecked(true);
            break;
        case CANCon::LAWICEL:
            ui->rbLawicel->setChecked(true);
            break;
        case CANCon::CANSERVER:
          ui->rbCANserver->setChecked(true);
          break;
        case CANCon::CANLOGSERVER:
          ui->rbCanlogserver->setChecked(true);
          break;
        case CANCon::PCAN_BASIC:
          ui->rbPCANBasic->setChecked(true);
          break;
        case CANCon::PICOFLEXRAY:
          ui->rbPicoFlexRay->setChecked(true);
          break;
        default: {}
    }

    /* refresh names whenever needed */
    //handleConnTypeChanged();

    switch(pType)
    {
        case CANCon::GVRET_SERIAL:
        case CANCon::LAWICEL:
        {
            int idx = ui->cbPort->findText(pPortName);
            if( idx<0 ) idx=0;
            ui->cbPort->setCurrentIndex(idx);
            break;
        }
        case CANCon::SERIALBUS:
        {
            int idx = ui->cbDeviceType->findText(pDriver);
            if (idx < 0) idx = 0;
            ui->cbDeviceType->setCurrentIndex(idx);
            idx = ui->cbPort->findText(pPortName);
            if( idx < 0 ) idx = 0;
            ui->cbPort->setCurrentIndex(idx);
            break;
        }
        case CANCon::REMOTE:
        {
            int idx = ui->cbPort->findText(pPortName);
            if (idx > -1) ui->cbPort->setCurrentIndex(idx);
            else ui->cbPort->addItem(pPortName);
            break;
        }
        case CANCon::KAYAK:
        {
            int idx = ui->cbPort->findText(pPortName);
            if (idx > -1) ui->cbPort->setCurrentIndex(idx);
            else ui->cbPort->addItem(pPortName);
            break;
        }
        case CANCon::MQTT:
            ui->cbPort->setCurrentText(pPortName);
            break;
        case CANCon::CANSERVER:
        case CANCon::CANLOGSERVER:
        case CANCon::PICOFLEXRAY:
        {
            ui->cbPort->setCurrentText(pPortName);
            break;
        }
        default: {}
    }
}

QString NewConnectionDialog::getPortName()
{
    switch( getConnectionType() ) {
    case CANCon::PCAN_BASIC:
    case CANCon::GVRET_SERIAL:
    case CANCon::SERIALBUS:
    case CANCon::REMOTE:
    case CANCon::MQTT:
    case CANCon::LAWICEL:
        return ui->cbPort->currentText();
    case CANCon::KAYAK:
        return ui->cbPort->currentText();
    case CANCon::CANSERVER:
    case CANCon::CANLOGSERVER:
    case CANCon::PICOFLEXRAY:
        return ui->cbPort->currentText();

    default:
        qDebug() << "getPortName: can't get port";
    }

    return "";
}

QString NewConnectionDialog::getDriverName()
{
    if (getConnectionType() == CANCon::SERIALBUS)
    {
        return ui->cbDeviceType->currentText();
    }
    return "N/A";
}

int NewConnectionDialog::getSerialSpeed()
{
    if (getConnectionType() == CANCon::LAWICEL)
    {
        return ui->cbSerialSpeed->currentText().toInt();
    }
    else return 0;
}

//connection types whose CAN speed / CAN FD / data rate are chosen in this dialog
bool NewConnectionDialog::hasBusSettings()
{
    return getConnectionType() == CANCon::PCAN_BASIC || getConnectionType() == CANCon::LAWICEL || getConnectionType() == CANCon::SERIALBUS;
}

//CAN speed and CAN FD data rate choices shared by LAWICEL and QtSerialBus. Defaults to 500k / 2M.
void NewConnectionDialog::fillBusSpeedLists()
{
    if (ui->cbCANSpeed->count() == 0)
    {
        ui->cbCANSpeed->addItem("10000");
        ui->cbCANSpeed->addItem("20000");
        ui->cbCANSpeed->addItem("50000");
        ui->cbCANSpeed->addItem("83333");
        ui->cbCANSpeed->addItem("100000");
        ui->cbCANSpeed->addItem("125000");
        ui->cbCANSpeed->addItem("250000");
        ui->cbCANSpeed->addItem("500000");
        ui->cbCANSpeed->addItem("1000000");
        ui->cbCANSpeed->setCurrentText("500000");
    }
    if (ui->cbDataRate->count() == 0)
    {
        ui->cbDataRate->addItem("1000000");
        ui->cbDataRate->addItem("2000000");
        ui->cbDataRate->addItem("4000000");
        ui->cbDataRate->addItem("5000000");
        ui->cbDataRate->setCurrentText("2000000");
    }
}

int NewConnectionDialog::getBusSpeed()
{
    if (hasBusSettings())
    {
        return ui->cbCANSpeed->currentText().toInt();
    }
    else return 0;
}

CANCon::type NewConnectionDialog::getConnectionType()
{
    if (ui->rbPCANBasic->isChecked()) return CANCon::PCAN_BASIC;
    if (ui->rbGVRET->isChecked()) return CANCon::GVRET_SERIAL;
    if (ui->rbSocketCAN->isChecked()) return CANCon::SERIALBUS;
    if (ui->rbRemote->isChecked()) return CANCon::REMOTE;
    if (ui->rbKayak->isChecked()) return CANCon::KAYAK;
    if (ui->rbMQTT->isChecked()) return CANCon::MQTT;
    if (ui->rbLawicel->isChecked()) return CANCon::LAWICEL;
    if (ui->rbCANserver->isChecked()) return CANCon::CANSERVER;
    if (ui->rbCanlogserver->isChecked()) return CANCon::CANLOGSERVER;
    if (ui->rbPicoFlexRay->isChecked()) return CANCon::PICOFLEXRAY;
    qDebug() << "getConnectionType: error";

    return CANCon::NONE;
}

bool NewConnectionDialog::isSerialBusAvailable()
{
    if (QCanBus::instance()->plugins().count() > 0) return true;
    return false;
}

int NewConnectionDialog::getDataRate()
{
    if (hasBusSettings())
    {
        return ui->cbDataRate->currentText().toInt();
    }
    else return 0;
}

bool NewConnectionDialog::isCanFd()
 {
     if (hasBusSettings())
     {
         return ui->cbCanFd->isChecked();
     }
     else return 0;
 }
