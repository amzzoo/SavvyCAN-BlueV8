#ifndef ISOTP_MESSAGE_H
#define ISOTP_MESSAGE_H

#include <Qt>
#include <QVector>
#include <can_structs.h>

//Now a child class of CommFrame. We just add the ability to track how long it was supposed to be and other
//ISOTP related details. But, mostly just CommFrame.
class ISOTP_MESSAGE : public CommFrame
{
public:
    int reportedLength = 0;
    int lastSequence = 0;
    bool isMultiframe = false;
    // Issue #4 7522133770: whether a received message answers the request the handler that
    // delivered it is waiting for (ISOTP_HANDLER::attribute). Only Matched carries the request's
    // ticket. Matched means consistent with that request (bus, ID pair, service, in time), not
    // proof: an outside tester asking the same thing of the same address looks the same.
    enum class Attribution : quint8 { Unrelated, Uncertain, Matched };
    Attribution attribution = Attribution::Unrelated;
    quint64 requestTicket = 0;
};

#endif // ISOTP_MESSAGE_H
