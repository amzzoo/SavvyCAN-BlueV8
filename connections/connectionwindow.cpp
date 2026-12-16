#include <QCanBus>
#include <QNetworkDatagram>
#include <QThread>
#include <QMessageBox>

#include "connectionwindow.h"
#include "mainwindow.h"
#include "helpwindow.h"
#include "ui_connectionwindow.h"
#include "connections/canconfactory.h"
#include "connections/canconmanager.h"
#ifdef BLUEV8_NATIVE_PCAN
#include "connections/pcanbasicconnection.h"
#endif
#include "canbus.h"
#include <QSettings>
#include <connections/newconnectiondialog.h>

ConnectionWindow::ConnectionWindow(QWidget *parent) :
    QDialog(parent),
    ui(new Ui::ConnectionWindow)
{
    ui->setupUi(this);
    setWindowFlags(Qt::Window);

    QSettings settings;

    qRegisterMetaType<CANBus>("CANBus");
    qRegisterMetaType<const CommFrame *>("const CommFrame *");
    qRegisterMetaType<const QList<CommFrame> *>("const QList<CommFrame> *");


    //List of devices with details. None of it can be edited. connection type, serialbus type, port name, number of buses, status
    connModel = new CANConnectionModel(this);
    ui->tableConnections->setModel(connModel);
    ui->tableConnections->setColumnWidth(0, 100);
    ui->tableConnections->setColumnWidth(1, 100);
    ui->tableConnections->setColumnWidth(2, 130);
    ui->tableConnections->setColumnWidth(3, 100);
    ui->tableConnections->setColumnWidth(4, 70);
    ui->tableConnections->setColumnWidth(5, 200);
    QHeaderView *HorzHdr = ui->tableConnections->horizontalHeader();
    HorzHdr->setStretchLastSection(true); //causes the data column to automatically fill the tableview

    ui->textConsole->setEnabled(false);
    ui->btnClearDebug->setEnabled(false);
    ui->btnSendHex->setEnabled(false);
    ui->btnSendText->setEnabled(false);
    ui->lineSend->setEnabled(false);

    // The application sets this to true at first start (CaptureLocation::applyFieldDefaults).
    if (settings.value("Main/SaveRestoreConnections", false).toBool())
    {
        /* load connection configuration */
        loadConnections();
        addDefaultConnection();
    }

    connect(ui->btnDisconnect, &QPushButton::clicked, this, &ConnectionWindow::handleRemoveConn); // <-- Disconnect
    connect(ui->btnSendHex, &QPushButton::clicked, this, &ConnectionWindow::handleSendHex);
    connect(ui->btnSendText, &QPushButton::clicked, this, &ConnectionWindow::handleSendText);
    connect(ui->ckEnableConsole, &QCheckBox::toggled, this, &ConnectionWindow::consoleEnableChanged);
    connect(ui->btnClearDebug, &QPushButton::clicked, this, &ConnectionWindow::handleClearDebugText);
    connect(ui->btnNewConnection, &QPushButton::clicked, this, &ConnectionWindow::handleNewConn); // <-- New connection
    connect(ui->btnResetConn, &QPushButton::clicked, this, &ConnectionWindow::handleResetConn); // <-- Reset
    connect(ui->tableConnections->selectionModel(), &QItemSelectionModel::currentRowChanged, this, &ConnectionWindow::currentRowChanged);
    connect(ui->tabBuses, &QTabBar::currentChanged, this, &ConnectionWindow::currentTabChanged);
    connect(ui->btnSaveBus, &QPushButton::clicked, this, &ConnectionWindow::saveBusSettings); // <-- Save settings
    connect(ui->btnMoveUp, &QPushButton::clicked, this, &ConnectionWindow::moveConnUp);
    connect(ui->btnMoveDown, &QPushButton::clicked, this, &ConnectionWindow::moveConnDown);


    ui->cbBusSpeed->addItem("33333");
    ui->cbBusSpeed->addItem("50000");
    ui->cbBusSpeed->addItem("83333");
    ui->cbBusSpeed->addItem("100000");
    ui->cbBusSpeed->addItem("125000");
    ui->cbBusSpeed->addItem("250000");
    ui->cbBusSpeed->addItem("500000");
    ui->cbBusSpeed->addItem("1000000");
    //ui->cbBusSpeed->addItem("75000");
    //ui->cbBusSpeed->addItem("166666");
    //ui->cbBusSpeed->addItem("233333");
    //ui->cbBusSpeed->addItem("400000");

    //CAN FD data phase rates (the list used to be empty apart from the bus's current rate)
    ui->cbDataRate->addItem("1000000");
    ui->cbDataRate->addItem("2000000");
    ui->cbDataRate->addItem("4000000");
    ui->cbDataRate->addItem("5000000");

    rxBroadcastGVRET = new QUdpSocket(this);
    //Need to make sure it tries to share the address in case there are
    //multiple instances of SavvyCAN running.
    rxBroadcastGVRET->bind(QHostAddress::AnyIPv4, 17222, QAbstractSocket::ShareAddress);
    connect(rxBroadcastGVRET, &QUdpSocket::readyRead, this, &ConnectionWindow::readPendingDatagrams);

    //Doing the same for socketcand/kayak hosts:
    rxBroadcastKayak = new QUdpSocket(this);
    rxBroadcastKayak->bind(QHostAddress::AnyIPv4, 42000, QAbstractSocket::ShareAddress);
    connect(rxBroadcastKayak, &QUdpSocket::readyRead, this, &ConnectionWindow::readPendingDatagrams);

}


void ConnectionWindow::readPendingDatagrams()
{
    //qDebug() << "Got a UDP frame!";
    while (rxBroadcastGVRET->hasPendingDatagrams()) {
        QNetworkDatagram datagram = rxBroadcastGVRET->receiveDatagram();
        if (!remoteDeviceIPGVRET.contains(datagram.senderAddress().toString()))
        {
            remoteDeviceIPGVRET.append(datagram.senderAddress().toString());
            //qDebug() << "Add new remote IP " << datagram.senderAddress().toString();
        }
    }
    while (rxBroadcastKayak->hasPendingDatagrams()) {
        QNetworkDatagram datagram = rxBroadcastKayak->receiveDatagram();
        //qDebug() << "Broadcast Datagram: " << QString::fromUtf8(datagram.data());
        QXmlStreamReader CANBeaconXml(QString::fromUtf8(datagram.data()));
        QString KayakHost;
        QString KayakBus;
        while(!CANBeaconXml.atEnd() && !CANBeaconXml.hasError())
        {
          CANBeaconXml.readNext();
          if(CANBeaconXml.name() == QString("CANBeacon") && !CANBeaconXml.isEndElement())
                KayakHost.append(CANBeaconXml.attributes().value("name"));

          if(CANBeaconXml.name() == QString("URL"))
                KayakHost.append(" (" + CANBeaconXml.readElementText() + ')');

          //Kayak can theoretically send multiple busses over one ports
          //TODO: implement this case in socketcand.cpp
          if(CANBeaconXml.name() == QString("Bus") && !CANBeaconXml.isEndElement())
                KayakBus.append(CANBeaconXml.attributes().value("name").toUtf8() + ",");

        }
        KayakHost = KayakBus.left(KayakBus.length() - 1) + "@" + KayakHost;

        QVector<QString> connectedPorts;
        if (connModel->rowCount() > 0)
        {
            for (int i = 0; i < connModel->rowCount(); i++)
            {
                CANConnection *var_conn = connModel->getAtIdx(i);
                connectedPorts.append(var_conn->getPort());
            }
        }

        if (connectedPorts.contains(KayakHost))
        {
            remoteDeviceKayak.removeOne(KayakHost);
        }

        if (!remoteDeviceKayak.contains(KayakHost) && !connectedPorts.contains(KayakHost))
        {
            remoteDeviceKayak.append(KayakHost);
            //qDebug() << "Add new remote IP " << datagram.senderAddress().toString();
        }
    }
}
ConnectionWindow::~ConnectionWindow()
{
    QList<CANConnection*>& conns = CANConManager::getInstance()->getConnections();

    // Submit PCAN teardown before any settings disk access. Configuration reads
    // below use the immutable snapshot and cannot queue behind a blocked SDK call.
    const auto closing = conns;
    for (auto* connection : closing) {
        const auto capture = connection->captureControlState();
        if (capture.supported && !capture.retirementReady && !capture.stopInFlight)
            connection->requestCaptureRetirement();
    }
    saveConnections();

    /* delete only connections whose Worker has handed ownership back */
    for (CANConnection* conn_p : closing) {
        const auto capture = conn_p->captureControlState();
        if (capture.supported && !capture.retirementReady) {
            qWarning() << "PCAN shutdown pending/unconfirmed; retaining connection owner without GUI wait";
            continue;
        }
        CANConManager::getInstance()->remove(conn_p);
        conn_p->stop();
        delete conn_p;
    }

    delete ui;
}

void ConnectionWindow::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    qDebug() << "Show connectionwindow";
    installEventFilter(this);
    readSettings();
    ui->tableConnections->selectRow(0);
    currentRowChanged(ui->tableConnections->currentIndex(), ui->tableConnections->currentIndex());
}

void ConnectionWindow::closeEvent(QCloseEvent *event)
{
    Q_UNUSED(event);
    removeEventFilter(this);
    writeSettings();
}

bool ConnectionWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (event->type() == QEvent::KeyRelease) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        switch (keyEvent->key())
        {
        case Qt::Key_F1:
            HelpWindow::getRef()->showHelp("connectionwindow.md");
            break;
        }
        return true;
    } else {
        // standard event processing
        return QObject::eventFilter(obj, event);
    }
    //return false;
}

void ConnectionWindow::readSettings()
{
    QSettings settings;
    if (settings.value("Main/SaveRestorePositions", false).toBool())
    {
        resize(settings.value("ConnWindow/WindowSize", QSize(956, 665)).toSize());
        move(Utility::constrainedWindowPos(settings.value("ConnWindow/WindowPos", QPoint(100, 100)).toPoint()));
    }
}

void ConnectionWindow::writeSettings()
{
    QSettings settings;

    if (settings.value("Main/SaveRestorePositions", false).toBool())
    {
        settings.setValue("ConnWindow/WindowSize", size());
        settings.setValue("ConnWindow/WindowPos", pos());
    }
}

void ConnectionWindow::consoleEnableChanged(bool checked) {
    ui->textConsole->setEnabled(checked);
    ui->btnClearDebug->setEnabled(checked);
    ui->btnSendHex->setEnabled(checked);
    ui->btnSendText->setEnabled(checked);
    ui->lineSend->setEnabled(checked);

    int selIdx = ui->tableConnections->currentIndex().row();

    if (selIdx == -1)
        return;

    CANConnection* conn_p = connModel->getAtIdx(selIdx);

    if (checked) { //enable console
        connect(conn_p, &CANConnection::debugOutput, this, &ConnectionWindow::getDebugText, Qt::UniqueConnection);
        connect(this, &ConnectionWindow::sendDebugData, conn_p, &CANConnection::debugInput, Qt::UniqueConnection);
    }
    else { //turn it off
        disconnect(conn_p, &CANConnection::debugOutput, nullptr, nullptr);
        disconnect(this, &ConnectionWindow::sendDebugData, conn_p, &CANConnection::debugInput);
    }
}

void ConnectionWindow::handleNewConn()
{
    NewConnectionDialog *thisDialog = new NewConnectionDialog(&remoteDeviceIPGVRET, &remoteDeviceKayak);
    CANCon::type newType;
    QString newPort;
    QString newDriver;
    int newSerialSpeed;
    int newBusSpeed;
    bool newCanFd;
    int newDataRate;
    bool newListenOnly = false;
    bool newActive = true;
    CANConnection *conn;

    if (thisDialog->exec() == QDialog::Accepted)
    {
        newType = thisDialog->getConnectionType();
        newPort = thisDialog->getPortName();
        newDriver = thisDialog->getDriverName();
        newSerialSpeed = thisDialog->getSerialSpeed();
        newBusSpeed = thisDialog->getBusSpeed();
        newCanFd=thisDialog->isCanFd();
        newDataRate = thisDialog->getDataRate();

        /* For SerialBus connections the dialog has no speed picker; restore last used settings */
        if (newType == CANCon::SERIALBUS) {
            QSettings cfg;
            if (newBusSpeed == 0)
                newBusSpeed = cfg.value("Main/LastSerialBusSpeed", 250000).toInt();
            if (!newCanFd)
                newCanFd = cfg.value("Main/LastSerialBusCanFd", false).toBool();
            if (newDataRate == 0)
                newDataRate = cfg.value("Main/LastSerialBusDataRate", 0).toInt();
            newListenOnly = cfg.value("Main/LastSerialBusListenOnly", false).toBool();
            newActive = cfg.value("Main/LastSerialBusActive", true).toBool();
        }

        conn = create(newType, newPort, newDriver, newSerialSpeed, newBusSpeed, newCanFd, newDataRate, newListenOnly, newActive, newType != CANCon::PCAN_BASIC);
        if (conn)
        {
            connModel->add(conn);
            ui->tableConnections->setCurrentIndex(connModel->index(connModel->rowCount() - 1, 1));
            persistConnections();
        }
    }
    delete thisDialog;
}

// Only a completed Worker handoff authorizes deletion/replacement. A failed
// request drops the UI intent and requires a new explicit action; no SDK retry loop.
bool ConnectionWindow::prepareCaptureAction(CANConnection* connection, bool reset)
{
    const auto capture = connection->captureControlState();
    if (!capture.supported || capture.retirementReady) return true;
    if (capture.startInFlight) {
        getDebugText(tr("Start is in progress; retain this connection and retry Remove/Reset after Start completes."));
        return false;
    }
    if (capture.stopInFlight || mPendingCaptureActions.contains(connection)) {
        getDebugText(tr("Stop is in progress; retain this connection until the worker returns."));
        return false;
    }
    // An AFM live-input session is never restored as a capture: the simulation owns it.
    const auto saved = mPendingResetStates.value(connection, ResetState{capture.active && !capture.liveInput, capture.scenario});
    connect(connection, &CANConnection::captureControlFinished,
            this, &ConnectionWindow::captureControlFinished, Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
    mPendingCaptureActions.insert(connection, {capture.stopRequest + 1, reset, saved.wasActive, saved.scenario});
    if (!connection->requestCaptureRetirement()) mPendingCaptureActions.remove(connection);
    return false;
}
void ConnectionWindow::captureControlFinished(quint64 request)
{
    auto* connection = qobject_cast<CANConnection*>(sender());
    const auto it = mPendingCaptureActions.find(connection);
    if (it == mPendingCaptureActions.end() || it->request != request) return;
    const auto action = it.value(); mPendingCaptureActions.erase(it);
    if (action.reset && !mPendingResetStates.contains(connection))
        mPendingResetStates.insert(connection, {action.wasActive, action.scenario});
    const auto capture = connection->captureControlState();
    if (!capture.retirementReady) {
        getDebugText(tr("Stop/Trace close remains unconfirmed; owner retained. Retry Stop, Remove or Reset explicitly."));
        return;
    }
    const int row = CANConManager::getInstance()->getConnections().indexOf(connection);
    if (row < 0) return;
    ui->tableConnections->selectRow(row);
    if (action.reset) {
        const auto saved = mPendingResetStates.value(connection);
        resetConnection(connection, saved.wasActive, saved.scenario);
    } else handleRemoveConn();
}

void ConnectionWindow::handleRemoveConn()
{
    int selIdx = ui->tableConnections->selectionModel()->currentIndex().row();
    if (selIdx <0) return;

    qDebug() << "remove connection at index: " << selIdx;

    CANConnection* conn_p = connModel->getAtIdx(selIdx);
    if(!conn_p) return;
    mPendingResetStates.remove(conn_p);
    if (!prepareCaptureAction(conn_p, false)) return;

    /* remove connection from model & manager */
    connModel->remove(conn_p);

    /* stop and delete connection */
    conn_p->stop();
    delete conn_p;
    persistConnections();

    /* select first connection in list */
    ui->tableConnections->selectRow(0);
}

void ConnectionWindow::handleResetConn()
{
    const int selIdx = ui->tableConnections->selectionModel()->currentIndex().row();
    if (selIdx < 0) return;
    auto* connection = connModel->getAtIdx(selIdx);
    if (!connection) return;
    const auto capture = connection->captureControlState();
    if (capture.startInFlight) {
        getDebugText(tr("Start is in progress; retry Reset after Start completes."));
        return;
    }
    if (!mPendingResetStates.contains(connection))
        mPendingResetStates.insert(connection, {capture.active && !capture.liveInput, capture.scenario});
    if (!prepareCaptureAction(connection, true)) return;
    const auto saved = mPendingResetStates.value(connection);
    resetConnection(connection, saved.wasActive, saved.scenario);
}

void ConnectionWindow::resetConnection(CANConnection* conn_p, bool restoreCapture, const QString& scenario)
{
    if (!conn_p) return;
    const int selIdx = CANConManager::getInstance()->getConnections().indexOf(conn_p);
    if (selIdx < 0) return;

    const auto capture = conn_p->captureControlState();
    const auto type = conn_p->getType();
    const QString port = conn_p->getPort();
    const QString driver = conn_p->getDriver();
    const int serSpeed = conn_p->getSerialSpeed();
    int busSpeed = 0, dataRate = 0;
    bool canFd = false, listenOnly = false, active = true;
    CANBus bus;
    if (conn_p->getBusSettings(0, bus)) {
        busSpeed = bus.getSpeed();
        canFd = bus.isCanFD();
        dataRate = bus.getDataRate();
        listenOnly = bus.isListenOnly();
        active = bus.isActive();
    } else {
#ifdef BLUEV8_NATIVE_PCAN
        // A failed initialization has no configured bus. Preserve the PCAN
        // request for Reset, without treating object creation as readiness.
        if (type == CANCon::PCAN_BASIC) {
            busSpeed = static_cast<PCANBasicConnection*>(conn_p)->requestedBitrate();
            listenOnly = true;
            active = true;
        }
#endif
    }

    conn_p->stop();
    auto* replacement = create(type, port, driver, serSpeed, busSpeed, canFd, dataRate,
                               listenOnly, active, !capture.supported);
    if (!replacement) return;
    // Keep the original capture intent if the factory is temporarily unavailable.
    mPendingResetStates.remove(conn_p);
    connModel->replace(selIdx, replacement);
    persistConnections();
    if (capture.supported && restoreCapture && !replacement->startCapture(scenario))
        getDebugText(tr("Reset completed but the previous PCAN capture could not be queued; connection remains idle."));
}

/* status */
void ConnectionWindow::connectionStatus(CANConStatus pStatus)
{    
    Q_UNUSED(pStatus);

    qDebug() << "ConnectionWindow::connectionStatus(CANConStatus pStatus)";

    int selIdx = ui->tableConnections->selectionModel()->currentIndex().row();
    connModel->refresh();
    ui->tableConnections->selectRow(selIdx);
}

void ConnectionWindow::setSuspendAll(bool pSuspend)
{
    QList<CANConnection*>& conns = CANConManager::getInstance()->getConnections();

    foreach(CANConnection* conn_p, conns)
        if (conn_p->getType() != CANCon::PCAN_BASIC) conn_p->suspend(pSuspend);

    connModel->refresh();
}

void ConnectionWindow::saveBusSettings()
{
    int selIdx = ui->tableConnections->currentIndex().row();
    int offset = ui->tabBuses->currentIndex();

    /* set parameters */
    if (selIdx == -1) {
        return;
    }
    else
    {
        CANConnection* conn_p = connModel->getAtIdx(selIdx);
        CANBus bus;
        if(!conn_p) return;

        if (!conn_p->getBusSettings(offset, bus))
        {
            qDebug() << "!!!!!!!!!!!!!!!!!!!!Could not retrieve bus settings!!!!!!!!!!!!!!!!!!!!!!!!!!!!!";
            return;
        }

        bus.setSpeed(ui->cbBusSpeed->currentText().toInt());
        bus.setActive(ui->ckEnable->isChecked());
        bus.setListenOnly(ui->ckListenOnly->isChecked());
        bus.setCanFD(ui->canFDEnable->isChecked());
        bus.setDataRate(ui->cbDataRate->currentText().toInt());

        /* Persist last SerialBus settings so new connections start with them */
        if (conn_p->getType() == CANCon::SERIALBUS) {
            QSettings cfg;
            if (bus.getSpeed() > 0) cfg.setValue("Main/LastSerialBusSpeed", bus.getSpeed());
            cfg.setValue("Main/LastSerialBusCanFd", bus.isCanFD());
            cfg.setValue("Main/LastSerialBusDataRate", bus.getDataRate());
            cfg.setValue("Main/LastSerialBusListenOnly", bus.isListenOnly());
            cfg.setValue("Main/LastSerialBusActive", bus.isActive());
        }

        conn_p->setBusSettings(offset, bus);
        persistConnections();
    }
}

void ConnectionWindow::populateBusDetails(int offset)
{
    int selIdx = ui->tableConnections->currentIndex().row();

    /* set parameters */
    if (selIdx == -1) {
        return;
    }
    else
    {
        //bool ret;
        //int numBuses;
        ui->canFDEnable->setVisible(false);
        ui->canFDEnable_label->setVisible(false);
        ui->dataRate_label->setVisible(false);
        ui->cbDataRate->setVisible(false);
        CANConnection* conn_p = connModel->getAtIdx(selIdx);
        CANBus bus;
        if(!conn_p) return;

        if (!conn_p->getBusSettings(offset, bus))
        {
            qDebug() << "Could not retrieve bus settings!";
            return;
        }

        //int busBase = CANConManager::getInstance()->getBusBase(conn_p);
        //ui->lblBusNum->setText(QString::number(busBase + offset));
        ui->ckListenOnly->setChecked(bus.isListenOnly());
        ui->ckEnable->setChecked(bus.isActive());
        if (conn_p->getType() == CANCon::type::SERIALBUS || conn_p->getType() == CANCon::type::LAWICEL ||
            bus.isCanFDCapable()) //GVRET: the device said this bus can do CAN FD (GET_FD reply)
        {
            ui->canFDEnable->setVisible(true);
            ui->canFDEnable_label->setVisible(true);
            ui->canFDEnable->setChecked(bus.isCanFD());
            ui->cbDataRate->setVisible(true);
            ui->dataRate_label->setVisible(true);
        }

        bool found = false;
        for (int i = 0; i < ui->cbBusSpeed->count(); i++)
        {
            if (bus.getSpeed() == ui->cbBusSpeed->itemText(i).toInt())
            {
                found = true;
                ui->cbBusSpeed->setCurrentIndex(i);
                break;
            }
        }

        if (!found) ui->cbBusSpeed->addItem(QString::number(bus.getSpeed()));
        found = false;
        for (int i = 0; i < ui->cbDataRate->count(); i++)
        {
            if (bus.getDataRate() == ui->cbDataRate->itemText(i).toInt())
            {
                found = true;
                ui->cbDataRate->setCurrentIndex(i);
                break;
            }
        }
        if (!found) ui->cbDataRate->addItem(QString::number(bus.getDataRate()));
    }
}

void ConnectionWindow::currentTabChanged(int newIdx)
{
    populateBusDetails(newIdx);
}

void ConnectionWindow::currentRowChanged(const QModelIndex &current, const QModelIndex &previous)
{
    int selIdx = current.row();
    CANConnection* prevConn = connModel->getAtIdx(previous.row());
    if(prevConn != nullptr)
        disconnect(prevConn, &CANConnection::debugOutput, nullptr, nullptr);
    disconnect(this, &ConnectionWindow::sendDebugData, nullptr, nullptr);

    /* set parameters */
    if (selIdx == -1) {
        ui->groupBus->setEnabled(false);
        return;
    }
    else
    {
        //bool ret;
        ui->groupBus->setEnabled(true);
        int numBuses;

        CANConnection* conn_p = connModel->getAtIdx(selIdx);
        if(!conn_p) return;

        //because this might have already been setup during the initial setup so tear that one down and then create the normal one.
        //disconnect(conn_p, &CANConnection::debugOutput, 0, 0);

        numBuses = conn_p->getNumBuses();
        int numB = ui->tabBuses->count();
        for (int i = 0; i < numB; i++) ui->tabBuses->removeTab(0);

        int busBase = CANConManager::getInstance()->getBusBase(conn_p);

        /*if (numBuses > 1)*/ for (int i = 0; i < numBuses; i++) ui->tabBuses->addTab(QString::number(busBase + i));

        populateBusDetails(0);
        if (ui->ckEnableConsole->isChecked())
        {
            connect(conn_p, &CANConnection::debugOutput, this, &ConnectionWindow::getDebugText, Qt::UniqueConnection);
            connect(this, &ConnectionWindow::sendDebugData, conn_p, &CANConnection::debugInput, Qt::UniqueConnection);
        }
    }
}

void ConnectionWindow::getDebugText(QString debugText) {
    ui->textConsole->append(debugText);
}

void ConnectionWindow::handleClearDebugText() {
    ui->textConsole->clear();
}

void ConnectionWindow::handleSendHex() {
    QByteArray bytes;
    QStringList tokens = ui->lineSend->text().split(' ');
    foreach (QString token, tokens) {
        bytes.append(token.toInt(nullptr, 16));
    }
    emit sendDebugData(bytes);
}

void ConnectionWindow::handleSendText() {
    QByteArray bytes;
    bytes = ui->lineSend->text().toLatin1();
    bytes.append('\r'); //add carriage return for line ending
    emit sendDebugData(bytes);
}

CANConnection* ConnectionWindow::create(CANCon::type pTye, QString pPortName, QString pDriver, int pSerialSpeed, int pBusSpeed, bool pCanFd, int pDataRate, bool pListenOnly, bool pActive, bool autoStart)
{
    CANConnection* conn_p = nullptr;

    /* create connection */
    conn_p = CanConFactory::create(pTye, pPortName, pDriver, pSerialSpeed, pBusSpeed, pCanFd, pDataRate, pListenOnly, pActive);
    if(conn_p)
    {
        /* connect signal */
        connect(conn_p, &CANConnection::status, this, &ConnectionWindow::connectionStatus);
        if (ui->ckEnableConsole->isChecked())
        {            
            //set up the debug console to operate if we've selected it. Doing so here allows debugging right away during set up
            connect(conn_p, &CANConnection::debugOutput, this, &ConnectionWindow::getDebugText, Qt::UniqueConnection);
        }
        /*TODO add return value and checks */
        if (autoStart) conn_p->start();
    }
    return conn_p;
}


void ConnectionWindow::loadConnections()
{
    QSettings settings;

    QStringList slist;
    QVariantList vlist;
    QVector<QString> portNames;
    QVector<QString> driverNames;
    QVector<int>    devTypes;
    QVector<int>    busSpeeds;
    QVector<int>    DataRates;
    QVector<int>    isCanFds;
    QVector<int>    serialSpeeds;
    QVector<int>    listenOnlys;
    QVector<int>    actives;

    slist = settings.value("connections/portNames").toStringList();
    portNames.reserve(slist.size());
    for (const QString &s : std::as_const(slist))
        portNames << s;
    slist.clear();

    slist = settings.value("connections/driverNames").toStringList();
    driverNames.reserve(slist.size());
    for (const QString &s : std::as_const(slist))
        driverNames << s;
    slist.clear();

    vlist = settings.value("connections/devTypes").toList();
    devTypes.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        devTypes << v.toInt();
    vlist.clear();

    vlist = settings.value("connections/busSpeeds").toList();
    busSpeeds.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        busSpeeds << v.toInt();
    vlist.clear();

    vlist = settings.value("connections/DataRates").toList();
    DataRates.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        DataRates << v.toInt();
    vlist.clear();

    vlist = settings.value("connections/CanFds").toList();
    isCanFds.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        isCanFds << v.toInt();
    vlist.clear();

    vlist = settings.value("connections/serialSpeeds").toList();
    serialSpeeds.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        serialSpeeds << v.toInt();
    vlist.clear();

    vlist = settings.value("connections/listenOnlys").toList();
    listenOnlys.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        listenOnlys << v.toInt();
    vlist.clear();

    vlist = settings.value("connections/actives").toList();
    actives.reserve(vlist.size());
    for (const QVariant &v : std::as_const(vlist))
        actives << v.toInt();
    vlist.clear();

    //don't load the connections if the three setting arrays above aren't all the same size.
    int err = 0;

    if (portNames.count() != driverNames.count() )
    {
        qDebug() << "portNames.count()" << portNames.count();
        err++;
    }

    if (devTypes.count() != driverNames.count() )
    {
        qDebug() << "devTypes.count()" << devTypes.count();
        err++;
    }

    if( busSpeeds.count() != driverNames.count() )
    {
        qDebug() << "devTypes.count()" << busSpeeds.count();
        err++;
    }

    if( isCanFds.count() != driverNames.count() )
    {
        qDebug() << "isCanFds.count()" << isCanFds.count();
        err++;
    }

    if( DataRates.count() != driverNames.count() )
    {
        qDebug() << "DataRates.count()" << DataRates.count();
        err++;
    }
    if( serialSpeeds.count() != driverNames.count() )
    {
        qDebug() << "serialSpeeds.count()" << serialSpeeds.count();
        err++;
    }

    /* listenOnlys is optional (older sessions won't have it); pad with zeros if missing */
    while (listenOnlys.count() < driverNames.count())
        listenOnlys.append(0);

    /* actives is optional (older sessions won't have it); default to active=true */
    while (actives.count() < driverNames.count())
        actives.append(1);

    if (err) {
        blockConnectionSave();
        return;
    }

    for(int i = 0 ; i < portNames.count() ; i++)
    {
        CANConnection* conn_p = create((CANCon::type)devTypes[i], portNames[i], driverNames[i], serialSpeeds[i], busSpeeds[i], isCanFds[i] ? true : false, DataRates[i], listenOnlys[i] ? true : false, actives[i] ? true : false, devTypes[i] != CANCon::PCAN_BASIC);
        if (!conn_p) {
            qWarning() << "Cannot restore saved connection: backend unavailable or configuration unsupported; type="
                       << devTypes[i] << "port=" << portNames[i];
            blockConnectionSave();
            continue;
        }
        /* add connection to model */
        connModel->add(conn_p);
    }

    if (connModel->rowCount() > 0) {
        ui->tableConnections->selectRow(0);
    }
}

// Issue #22 (asked in #20): BlueV8 starts with the PCAN-Basic connection already in the list. Only
// when the list is empty; saved connections, also ones that could not be restored, stay as they are.
// The values are the New Connection dialog's. Nothing is started here.
void ConnectionWindow::addDefaultConnection()
{
#ifdef BLUEV8_NATIVE_PCAN
    if (mConnectionSaveBlocked || connModel->rowCount() > 0) return;
    auto* connection = create(CANCon::PCAN_BASIC, QStringLiteral("PCAN_USBBUS1"), QString(), 0, 500000,
                              false, 0, false, true, false);
    if (!connection) return;
    connModel->add(connection);
    ui->tableConnections->selectRow(0);
    persistConnections();
#endif
}

void ConnectionWindow::blockConnectionSave()
{
    // An incomplete runtime list must never replace the original saved list.
    // Keep this protection for the lifetime of the window, including later edits.
    if (mConnectionSaveBlocked) return;
    mConnectionSaveBlocked = true;
    const QString warning = tr("Some saved connections could not be restored. The original connection configuration has been preserved. Connection list changes in this session will not be saved automatically.");
    ui->label_4->setText(warning);
    ui->label_4->setWordWrap(true);
    auto* message = new QMessageBox(QMessageBox::Warning, tr("Connection configuration preserved"),
                                   warning, QMessageBox::Ok, this);
    message->setObjectName("connectionRestoreWarning");
    message->setAttribute(Qt::WA_DeleteOnClose);
    message->open();
}

// Issue #2: the list is saved as soon as it changes, not only when the window closes,
// so a crash or a killed process keeps the configuration. Nothing is started here.
void ConnectionWindow::persistConnections()
{
    if (QSettings().value("Main/SaveRestoreConnections", false).toBool()) saveConnections();
}

void ConnectionWindow::saveConnections()
{
    if (mConnectionSaveBlocked) return;

    QList<CANConnection*>& conns = CANConManager::getInstance()->getConnections();

    QSettings settings;
    QVector<QString> portNames;
    QVector<QString> driverNames;
    QVector<int> devTypes;
    QVector<int> serialSpeeds;
    QVector<int> busSpeeds;
    QVector<int> DataRates;
    QVector<int> CanFds;
    QVector<int> ListenOnlys;
    QVector<int> Actives;

    QStringList  slist;
    QVariantList vlist;

    /* save connections */
    foreach(CANConnection* conn_p, conns)
    {
        CANBus bus;

        /* Always append to every array so all arrays stay the same length.
           Unconfigured buses keep defaults, except for PCAN's immutable bitrate request. */
        if (conn_p->getBusSettings(0, bus)) {
            busSpeeds.append(bus.getSpeed());
            CanFds.append(bus.isCanFD() ? 1 : 0);
            DataRates.append(bus.getDataRate());
            ListenOnlys.append(bus.isListenOnly() ? 1 : 0);
            Actives.append(bus.isActive() ? 1 : 0);
        } else {
            int busSpeed = 0;
#ifdef BLUEV8_NATIVE_PCAN
            if (conn_p->getType() == CANCon::PCAN_BASIC)
                busSpeed = static_cast<PCANBasicConnection*>(conn_p)->requestedBitrate();
#endif
            busSpeeds.append(busSpeed);
            CanFds.append(0);
            DataRates.append(0);
            ListenOnlys.append(0);
            Actives.append(1);
        }
        serialSpeeds.append(conn_p->getSerialSpeed());
        portNames.append(conn_p->getPort());
        devTypes.append(conn_p->getType());
        driverNames.append(conn_p->getDriver());
    }

    slist.clear();
    slist.reserve(portNames.size());
    for (const QString &s : portNames)
        slist << s;
    settings.setValue("connections/portNames", slist);

    slist.clear();
    slist.reserve(driverNames.size());
    for (const QString &s : driverNames)
        slist << s;
    settings.setValue("connections/driverNames", slist);

    slist.clear();
    vlist.reserve(devTypes.size());
    for (int v : devTypes)
        vlist << v;
    settings.setValue("connections/devTypes", vlist);

    vlist.clear();
    vlist.reserve(serialSpeeds.size());
    for (int v : serialSpeeds)
        vlist << v;
    settings.setValue("connections/serialSpeeds", vlist);

    vlist.clear();
    vlist.reserve(busSpeeds.size());
    for (int v : busSpeeds)
        vlist << v;
    settings.setValue("connections/busSpeeds", vlist);

    vlist.clear();
    vlist.reserve(DataRates.size());
    for (int v : DataRates)
        vlist << v;
    settings.setValue("connections/DataRates", vlist);

    vlist.clear();
    vlist.reserve(CanFds.size());
    for (int v : CanFds)
        vlist << v;
    settings.setValue("connections/CanFds", vlist);

    vlist.clear();
    vlist.reserve(ListenOnlys.size());
    for (int v : ListenOnlys)
        vlist << v;
    settings.setValue("connections/listenOnlys", vlist);

    vlist.clear();
    vlist.reserve(Actives.size());
    for (int v : Actives)
        vlist << v;
    settings.setValue("connections/actives", vlist);
}

void ConnectionWindow::moveConnUp()
{
    int selIdx = ui->tableConnections->selectionModel()->currentIndex().row();
    if (selIdx > 0 && connModel->moveConnection(selIdx, selIdx - 1))
    {
        ui->tableConnections->selectRow(selIdx - 1);
        persistConnections();
    }
}

void ConnectionWindow::moveConnDown()
{
    int selIdx = ui->tableConnections->selectionModel()->currentIndex().row();
    if (selIdx >= 0 && selIdx < connModel->rowCount() - 1
        && connModel->moveConnection(selIdx, selIdx + 1))
    {
        ui->tableConnections->selectRow(selIdx + 1);
        persistConnections();
    }
}
