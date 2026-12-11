#include "handler_factory.h"
#include "isotp_handler.h"
#include "diagnosticsettings.h"
#include "connections/canconmanager.h"
#include "mainwindow.h"

ISOTP_HANDLER* HandlerFactory::createISOTPHandler()
{
    // Issue #4 audit 7514603428: sending says what became of each frame (submitFrame and
    // frameTransmitResult), and received frames come by protocolFramesReceived, which a PCAN
    // send session feeds independent of the display queue.
    auto *handler = new ISOTP_HANDLER(*MainWindow::getReference()->getCommFrameModel()->getListReference(),
            /* canSendCallback */ ISOTP_HANDLER::TicketSendCallback([](const CommFrame& pFrame){ return CANConManager::getInstance()->submitFrame(pFrame); }),
            /* getNoOfBusesCallback */ [](void){  return CANConManager::getInstance()->getNumBuses(); },
            /* pendingConn */ [](ISOTP_HANDLER* handler) -> QMetaObject::Connection {
            return QObject::connect(
                    CANConManager::getInstance(),
                    &CANConManager::protocolFramesReceived,
                    handler,
                    [handler](CANConnection*, const QVector<CommFrame>& frames){
                    handler->rapidFrames(frames);
                    });
            }, 0);
    QObject::connect(CANConManager::getInstance(), &CANConManager::frameTransmitResult, handler, &ISOTP_HANDLER::transmitResult);
    // Issue #19 round 2: a request sent through a PCAN send session takes answers only after its echo.
    QObject::connect(CANConManager::getInstance(), &CANConManager::frameConfirmed, handler, &ISOTP_HANDLER::frameConfirmed);
    // Issue #4 7526447639: the saved response window, for the window opened now; the OBD-II Poller
    // and the UDS Scanner set it again at each Start.
    const DiagnosticSettings diagnostics = DiagnosticSettings::load();
    handler->setResponseWindow(diagnostics.isotpResponseWindowMs);
    handler->setFlowControlTimeout(diagnostics.isotpFlowControlMs);
    return handler;
}

UDS_HANDLER* HandlerFactory::createUDSHandler() {
        ISOTP_HANDLER *isoHandler = HandlerFactory::createISOTPHandler();
    return new UDS_HANDLER(isoHandler,
            /* getNoOfBusesCallback */ [](void){  return CANConManager::getInstance()->getNumBuses(); },
            /* pendingConn */ [isoHandler](UDS_HANDLER* handler) -> QMetaObject::Connection {
            return QObject::connect(
                    isoHandler,
                    &ISOTP_HANDLER::newISOMessage,
                    handler,
                    [handler](ISOTP_MESSAGE msg){
                    handler->gotISOTPFrame(msg);
                    });
            });
}
