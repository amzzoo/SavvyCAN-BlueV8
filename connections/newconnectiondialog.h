#ifndef NEWCONNECTIONDIALOG_H
#define NEWCONNECTIONDIALOG_H

#include <QDialog>
#include <QCanBusDeviceInfo>
#include <QSerialPortInfo>
#include <QDebug>
#include <QUdpSocket>
#include "canconnectionmodel.h"
#include "connections/canconnection.h"

namespace Ui {
class NewConnectionDialog;
}

class NewConnectionDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NewConnectionDialog(QVector<QString>* gvretips, QVector<QString>* kayakips, QWidget *parent = nullptr);
    ~NewConnectionDialog();

    CANCon::type getConnectionType();
    QString getPortName();
    QString getDriverName();
    int getSerialSpeed();
    int getBusSpeed();
    bool isCanFd();
    int getDataRate();

public slots:
    void handleConnTypeChanged();
    void handleDeviceTypeChanged();
    void handleCreateButton();

    // Issue #2: the PCAN-Basic check shown when PCAN is selected ("" while checking).
    QString pcanCheckText() const;
    bool pcanCheckBlocksStart() const { return mPcanBlocks; }
    bool pcanCheckRunning() const { return mPcanChecks > 0; }

private:
    Ui::NewConnectionDialog *ui;
    class QLabel *mPcanStatus = nullptr;
    int mPcanChecks = 0;
    bool mPcanBlocks = false;
    void checkPcan(bool refresh);
    QList<QSerialPortInfo> ports;
    QList<QCanBusDeviceInfo> canDevices;
    QVector<QString>* remoteDeviceIPGVRET;
    QVector<QString>* remoteBusKayak;

    void selectPCANBasic();
    void selectSerial();
    void selectKvaser();
    void selectSocketCan();
    void selectRemote();
    void selectKayak();
    void selectMQTT();
    void selectLawicel();
    void selectCANserver();
    void selectPicoFlexRay();
    void selectCANlogserver();
    bool isSerialBusAvailable();
    void setPortName(CANCon::type pType, QString pPortName, QString pDriver);
    void fillBusSpeedLists();
    bool hasBusSettings();
};

#endif // NEWCONNECTIONDIALOG_H
