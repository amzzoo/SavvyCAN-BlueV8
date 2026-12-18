#include "canframemodel.h"

#include <QFile>
#include <QApplication>
#include <QBitArray>
#include <QPainter>
#include <QSet>
#include <QPalette>
#include <QColor>
#include <QBrush>
#include <QDateTime>
#include <QSettings>
#include "utility.h"
#include "bus_protocols/diagnosticids.h"
#include "bus_protocols/diagnosticsettings.h"
#include <algorithm>
#include <new>

CommFrameModel::~CommFrameModel()
{
    frames.clear();
    filteredFrames.clear();
    filters.clear();
    busFilters.clear();
}

int CommFrameModel::rowCount(const QModelIndex &parent) const
{
    Q_UNUSED(parent);
    if (filteredFrames.data())
    {
        int rows = filteredFrames.count();
        return rows;
    }

     //just in case somehow data is invalid which I have seen before.
    //But, this should not happen so issue a debugging message too
    qDebug() << "Invalid data for filteredFrames. Returning 0.";
    return 0;
}

int CommFrameModel::totalFrameCount()
{
    int count;
    count = frames.count();
    return count;
}

int CommFrameModel::columnCount(const QModelIndex &index) const
{
    Q_UNUSED(index);

    if(useHexAndDecMode)
        return (int)Column::NUM_COLUMN;
    else
        return (int)Column::NUM_COLUMN-1;
}

CommFrameModel::CommFrameModel(QObject *parent)
    : QAbstractTableModel(parent)
{
    int maxFramesDefault;
    if (QSysInfo::WordSize > 32)
    {
        qDebug() << "64 bit OS detected. Requesting a large preallocation";
        maxFramesDefault = 10000000;
    }
    else //if compiling for 32 bit you can't ask for gigabytes of preallocation so tone it down.
    {
        qDebug() << "32 bit OS detected. Requesting a much restricted prealloc";
        maxFramesDefault = 2000000;
    }

    QSettings settings;
    preallocSize = settings.value("Main/MaximumFrames", maxFramesDefault).toInt();

    //Each CommFrame object takes up 56 bytes and we're allocating two arrays here so take the
    //# of pre-alloc frames and multiply by 112 to get the RAM usage. This is around 1GiB for the default.

    //the goal is to prevent a reallocation from ever happening
    //this is pretty wasteful. We're storing all frames twice. It may be better for filteredFrames to be a list of pointers.
    //Pointers take up 8 bytes instead of 56 so this is quite a savings for RAM usage. But, then filteredFrames would
    //work differently from frames above so the two could not be used interchangeably. Still think about what can be done.
    // BlueV8 issue #15 (7559491139); Claude Code. A Maximum Frames this PC cannot reserve room for must
    // not stop BlueV8 from starting: then room for the default instead (a smaller Maximum Frames is
    // kept), else no room reserved, and the list keeps at most that many frames (growing towards a
    // count that could not be reserved would run out of memory during a capture). A warning says so.
    reserveSize = preallocSize;
    if (!reserveFrames(frames, reserveSize) || !reserveFrames(filteredFrames, reserveSize))
    {
        const qsizetype asked = reserveSize;
        frames = QVector<CommFrame>(); // gives back the room one of them got
        filteredFrames = QVector<CommFrame>();
        preallocSize = uint32_t(qMin<qsizetype>(asked, maxFramesDefault));
        reserveSize = preallocSize;
        const bool reserved = asked > reserveSize && reserveFrames(frames, reserveSize) && reserveFrames(filteredFrames, reserveSize);
        if (!reserved)
        {
            frames = QVector<CommFrame>();
            filteredFrames = QVector<CommFrame>();
            reserveSize = 0;
        }
        qWarning().noquote() << QStringLiteral("WARNING: Maximum Frames (Main/MaximumFrames; BlueV8 Settings, Capture page) is "
                                               "%1, but this PC could not reserve room for that many frames. The frame list "
                                               "keeps at most %2 frames%3, %4.")
                                    .arg(asked)
                                    .arg(preallocSize)
                                    .arg(qsizetype(preallocSize) < asked ? QStringLiteral(" (the default)") : QString())
                                    .arg(reserved ? QStringLiteral("with room reserved") : QStringLiteral("without room reserved"));
    }

    dbcHandler = DBCHandler::getReference();
    interpretFrames = false;
    overwriteDups = false;
    changingOnly = false;
    filtersPersistDuringClear = false;
    useHexMode = true;
    useColorsByCanId = false;
    ignoreDBCColors = false;
    useHexAndDecMode = false;
    timeStyle = TS_MICROS;
    timeOffset = 0;
    needFilterRefresh = false;
    lastUpdateNumFrames = 0;
    timeFormat =  "MMM-dd HH:mm:ss.zzz";
    sortDirAsc = false;
    bytesPerLine = 8;
}

bool CommFrameModel::reserveFrames(QVector<CommFrame> &list, qsizetype n)
{
    Q_ASSERT(list.isEmpty());
    if (n <= 0) return true; // nothing to reserve
    if (reserveForTest) return reserveForTest(n);
    try
    {
        list.reserve(n);
    }
    catch (const std::bad_alloc &)
    {
        list = QVector<CommFrame>();
        return false;
    }
    if (list.capacity() >= n) return true;
    list = QVector<CommFrame>();
    return false;
}

void CommFrameModel::reserveAgain(QVector<CommFrame> &list)
{
    // Issue #15: as at start, never a crash when the room cannot be had now; the list grows as frames come.
    if (!reserveFrames(list, reserveSize))
        qWarning().noquote() << QStringLiteral("WARNING: could not reserve room for %1 frames again; the frame list grows "
                                               "as frames come (at most %2).").arg(reserveSize).arg(preallocSize);
}

void CommFrameModel::setBytesPerLine(int bpl)
{
    bytesPerLine = bpl;
}

void CommFrameModel::setHexMode(bool mode)
{
    if (useHexMode != mode)
    {
        this->beginResetModel();
        useHexMode = mode;
        Utility::decimalMode = !useHexMode;
        this->endResetModel();
    }
}

void CommFrameModel::setUseColorsByCanId(bool mode)
{
    if (useColorsByCanId != mode)
    {
        this->beginResetModel();
        useColorsByCanId = mode;
        this->endResetModel();
    }
}

void CommFrameModel::setHexAndDecMode(bool mode)
{
    if (useHexAndDecMode != mode)
    {
        this->beginResetModel();
        useHexAndDecMode = mode;
        this->endResetModel();
    }
}

void CommFrameModel::setTimeStyle(TimeStyle newStyle)
{
    if (timeStyle != newStyle)
    {
        this->beginResetModel();
        timeStyle = newStyle;
        Utility::timeStyle = newStyle;
        this->endResetModel();
    }
}

void CommFrameModel::setInterpretMode(bool mode)
{
    //if the state of interpretFrames changes then we need to reset the model
    //so that QT will refresh the view properly
    if (interpretFrames != mode)
    {
        this->beginResetModel();
        interpretFrames = mode;
        this->endResetModel();
    }
}

bool CommFrameModel::getInterpretMode()
{
    return interpretFrames;
}

void CommFrameModel::setTimeFormat(QString format)
{
    Utility::timeFormat = format;
    timeFormat = format;
    beginResetModel(); //reset model to show new time format
    endResetModel();
}

void CommFrameModel::setIgnoreDBCColors(bool mode)
{
    if(ignoreDBCColors != mode)
    {
        beginResetModel(); //reset model to update the view
        ignoreDBCColors = mode;
        endResetModel();
    }
}

/*
 * Scan all frames for the smallest timestamp and offset all timestamps so that smallest one is at 0
*/
void CommFrameModel::normalizeTiming()
{
    mutex.lock();
    if (frames.count() == 0) 
    {
        mutex.unlock();
        return;
    }
    timeOffset = frames[0].timeStamp().microSeconds();
    qint64 prevStamp = 0;

    //find the absolute lowest timestamp in the whole time. Needed because maybe timestamp was reset in the middle.
    for (int j = 0; j < frames.count(); j++)
    {
        if (frames[j].timeStamp().microSeconds() < timeOffset) timeOffset = frames[j].timeStamp().microSeconds();
    }

    for (int i = 0; i < frames.count(); i++)
    {
        qint64 thisStamp = frames[i].timeStamp().microSeconds() - timeOffset;
        if (thisStamp <= prevStamp)
        {
            timeOffset -= prevStamp;
        }
        frames[i].setTimeStamp(CommFrame::TimeStamp(0, thisStamp));
    }

    this->beginResetModel();
    for (int i = 0; i < filteredFrames.count(); i++)
    {
        filteredFrames[i].setTimeStamp(CommFrame::TimeStamp(0, filteredFrames[i].timeStamp().microSeconds() - timeOffset));
    }
    this->endResetModel();

    mutex.unlock();
}

void CommFrameModel::setOverwriteMode(bool mode)
{
    overwriteDups = mode;
    recalcOverwrite();
}

void CommFrameModel::setClearMode(bool mode)
{
    filtersPersistDuringClear = mode;
}

void CommFrameModel::setFilterState(unsigned int ID, bool state)
{
    if (!filters.contains(ID)) return;
    filters[ID] = state;
    sendRefresh();
}

void CommFrameModel::setFilterStatesBatch(const QList<QPair<int,bool>> &updates)
{
    bool anyChanged = false;
    for (const auto &pair : updates)
    {
        if (filters.contains(pair.first))
        {
            filters[pair.first] = pair.second;
            anyChanged = true;
        }
    }
    if (anyChanged) sendRefresh();
}

void CommFrameModel::setBusFilterState(unsigned int BusID, bool state)
{
    if (!busFilters.contains(BusID)) return;
    busFilters[BusID] = state;
    sendRefresh();
}

void CommFrameModel::setAllFilters(bool state)
{
    QMap<int, bool>::iterator it;
    for (it = filters.begin(); it != filters.end(); ++it)
    {
        it.value() = state;
    }
    sendRefresh();
}

void CommFrameModel::setSearchFilter(const QString &text)
{
    // strip leading "0x" or "0X" to keep comparison clean
    QString stripped = text;
    if (stripped.startsWith("0x", Qt::CaseInsensitive))
        stripped = stripped.mid(2);
    m_searchFilter = stripped;
    sendRefresh();
}

/*
 * There is probably a more correct way to have done this but below are several functions that collectively implement
 * quicksort on the columns and interpret the columns numerically. But, correct or not, this implementation is quite fast
 * and sorts the columns properly.
*/
uint64_t CommFrameModel::getCommFrameVal(QVector<CommFrame> *frames, int row, Column col)
{
    uint64_t temp = 0;
    if (row >= frames->count()) return 0;
    CommFrame frame = frames->at(row);
    switch (col)
    {
    case Column::TimeStamp:
        if (overwriteDups) return frame.getTimeDelta();
        return frame.timeStamp().microSeconds();
    case Column::FrameId:
        return frame.frameId();
    case Column::Type:
        if (frame.hasExtendedFrameFormat())  temp |= 1;
        temp = temp | ((int)frame.frameType() * 2);
        return 0;
    case Column::FrameCount:
        if (overwriteDups) return frame.getFrameCount();
        return 0;
    case Column::Direction:
        if (frame.isReceived()) return 1;
        return 0;
    case Column::Bus:
        return static_cast<uint64_t>(frame.getBus());
    case Column::Length:
        return static_cast<uint64_t>(frame.payload().length());
    case Column::ASCII: //sort both the same for now
    case Column::Data:
        for (int i = 0; i < std::min(static_cast<int>(frame.payload().length()), 8); i++)
            temp += (static_cast<uint64_t>(frame.payload()[i]) << (56 - (8 * i)));
        //qDebug() << temp;
        return temp;
    case Column::NUM_COLUMN:
        return 0;
    }
    return 0;
}

void CommFrameModel::qSortCommFrameAsc(QVector<CommFrame> *frames, Column column, int lowerBound, int upperBound)
{
    int p, i, j;
    qDebug() << "Lower " << lowerBound << " Upper" << upperBound;
    if (lowerBound < upperBound)
    {
        uint64_t piv = getCommFrameVal(frames, lowerBound + (upperBound - lowerBound) / 2, column);
        i = lowerBound - 1;
        j = upperBound + 1;
        for (;;){
            do {
                i++;
            } while ((i < upperBound) && getCommFrameVal(frames, i, column) < piv);

            do
            {
                j--;
            } while ((j > lowerBound) && getCommFrameVal(frames, j, column) > piv);
            if (i < j) {
                CommFrame temp = frames->at(i);
                frames->replace(i, frames->at(j));
                frames->replace(j, temp);
            }
            else {p = j; break;}
        }

        qSortCommFrameAsc(frames, column, lowerBound, p);
        qSortCommFrameAsc(frames, column, p+1, upperBound);
    }
}

void CommFrameModel::qSortCommFrameDesc(QVector<CommFrame> *frames, Column column, int lowerBound, int upperBound)
{
    int p, i, j;
    qDebug() << "Lower " << lowerBound << " Upper" << upperBound;
    if (lowerBound < upperBound)
    {
        uint64_t piv = getCommFrameVal(frames, lowerBound + (upperBound - lowerBound) / 2, column);
        i = lowerBound - 1;
        j = upperBound + 1;
        for (;;){
            do {
                i++;
            } while ((i < upperBound) && getCommFrameVal(frames, i, column) > piv);

            do
            {
                j--;
            } while ((j > lowerBound) && getCommFrameVal(frames, j, column) < piv);
            if (i < j) {
                CommFrame temp = frames->at(i);
                frames->replace(i, frames->at(j));
                frames->replace(j, temp);
            }
            else {p = j; break;}
        }

        qSortCommFrameDesc(frames, column, lowerBound, p);
        qSortCommFrameDesc(frames, column, p+1, upperBound);
    }
}

void CommFrameModel::sortByColumn(int column)
{
    sortDirAsc = !sortDirAsc;
    if (sortDirAsc) qSortCommFrameAsc(&filteredFrames, Column(column), 0, filteredFrames.count()-1);
    else qSortCommFrameDesc(&filteredFrames, Column(column), 0, filteredFrames.count()-1);

    mutex.lock();
    beginResetModel();
    endResetModel();
    mutex.unlock();
}

//End of custom sorting code

void CommFrameModel::recalcOverwrite()
{
    if (!overwriteDups) return; //no need to do a thing if mode is disabled

    qDebug() << "recalcOverwrite called in model";

    mutex.lock();
    beginResetModel();

    //Look at the current list of frames and turn it into just a list of unique IDs
    QHash<uint64_t, CommFrame> overWriteFrames;
    uint64_t idAugmented; //id in lower 29 bits, bus number shifted up 29 bits
    foreach(CommFrame frame, frames)
    {
        //CAN, CAN FD and FlexRay frames (FlexRay null frames too: a slot that only sends null frames still exists)
        if (!frame.isDataFrame() && !frame.isFlexRay()) continue;

        idAugmented = frame.frameId();
        idAugmented = idAugmented + (frame.getBus() << 29ull);
        if (passesFrameFilters(frame))
        {
            if (!overWriteFrames.contains(idAugmented))
            {
                frame.setTimeDelta(0);
                frame.setFrameCount(1);
                overWriteFrames.insert(idAugmented, frame);
            }
            else
            {
                frame.setTimeDelta(frame.timeStamp().microSeconds() - overWriteFrames[idAugmented].timeStamp().microSeconds());
                frame.setFrameCount(overWriteFrames[idAugmented].getFrameCount() + 1);
                overWriteFrames[idAugmented] = frame;
            }
        }
    }
    //Then replace the old list of frames with just the unique list

    filteredFrames.clear();
    reserveAgain(filteredFrames); // issue #15: while empty, then the frames (it used to reserve after them)
    filteredFrames.append(overWriteFrames.values());

    if (changingOnly)
    {
        QVector<CommFrame> changingFiltered;
        QHash<quint64, QByteArray> newSeen;
        for (const CommFrame &f : filteredFrames)
        {
            quint64 ckey = changingKey(f);
            if (!lastSeenData.contains(ckey) || lastSeenData[ckey] != f.payload())
                changingFiltered.append(f);
            newSeen[ckey] = f.payload();
        }
        filteredFrames = changingFiltered;
        lastSeenData = newSeen;
    }

    /*for (int i = 0; i < frames.count(); i++)
    {
        if (filters[frames[i].frameId()] && busFilters[frames[i].bus])
        {
            filteredFrames.append(frames[i]);
        }
    }*/

    endResetModel();
    mutex.unlock();
}

QVariant CommFrameModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return QVariant();

    if (index.row() >= (filteredFrames.count()))
        return QVariant();

    return frameData(filteredFrames.at(index.row()), index.row(), Column(index.column()), role);
}

QVariant CommFrameModel::frameData(const CommFrame &frame, int row, Column column, int role) const
{
    QString tempString;
    const CommFrame thisFrame = frame;
    QVariant ts;

    const QByteArray payload = thisFrame.payload();
    const unsigned char *data = reinterpret_cast<const unsigned char *>(payload.constData());
    int dataLen = payload.length();

    if (role == Qt::BackgroundRole)
    {
        if (dbcHandler != nullptr && interpretFrames && !ignoreDBCColors)
        {
            DBC_MESSAGE *msg = dbcHandler->findMessage(thisFrame);
            if (msg != nullptr)
            {
                return msg->bgColor;
            }
        }

        if (useColorsByCanId)
        {
            QString frameStr = Utility::formatCANID(thisFrame.frameId(), thisFrame.hasExtendedFrameFormat());
            // Color rows by the value in the "category" column
            return QBrush(Utility::colorForString(frameStr));
        }

        return (row % 2) ?
            QApplication::palette().color(QPalette::Base) :
            QApplication::palette().color(QPalette::AlternateBase);
    }

    if (role == Qt::ForegroundRole)
    {
        switch (frameKind(thisFrame)) // issue #4 7552123787 item 6
        {
        case FrameKind::Unusual: return unusualColor();
        case FrameKind::DiagnosticSent: return sentColor(); // issue #22 7786569171
        case FrameKind::DiagnosticAnswer: return answerColor();
        case FrameKind::DiagnosticRequest: return requestColor();
        case FrameKind::Normal: break;
        }
        if (dbcHandler != nullptr && interpretFrames && !ignoreDBCColors)
        {
            DBC_MESSAGE *msg = dbcHandler->findMessage(thisFrame);
            if (msg != nullptr)
            {
                return msg->fgColor;
            }
        }

        return QApplication::palette().color(QPalette::WindowText);
    }

    if (role == Qt::TextAlignmentRole)
    {
        switch(column)
        {
        case Column::TimeStamp:
            return Qt::AlignRight;
        case Column::FrameId:
        case Column::Direction:
        case Column::Type:
        case Column::Bus:
        case Column::FrameCount:
        case Column::Length:
            return Qt::AlignHCenter;
        default:
            return Qt::AlignLeft;
        }
    }

    if (role == Qt::DisplayRole) {
        switch (column)
        {
        case Column::TimeStamp:
            //Reformatting the output a bit with custom code
            if (overwriteDups)
            {
                if (timeStyle == TS_SECONDS) return QString::number(thisFrame.getTimeDelta() / 1000000.0, 'f', 5);
                return QString::number(thisFrame.getTimeDelta());
            }
            else ts = Utility::formatTimestamp(thisFrame.timeStamp().microSeconds());
            if (ts.typeId() == QMetaType::Double) return QString::number(ts.toDouble(), 'f', 5); //never scientific notation, 5 decimal places
            if (ts.typeId() == QMetaType::LongLong) return QString::number(ts.toLongLong()); //never scientific notion, all digits shown
            if (ts.typeId() == QMetaType::QDateTime) return ts.toDateTime().toString(timeFormat); //custom set format for dates and times
            return Utility::formatTimestamp(thisFrame.timeStamp().microSeconds());
        case Column::FrameId:
            return Utility::formatCANID(thisFrame.frameId(), thisFrame.hasExtendedFrameFormat());
        case Column::Type:
            switch (thisFrame.frameType())
            {
            case CommFrame::FrameType::CANDataFrame:
                tempString = "C";
                break;
            case CommFrame::FrameType::CANFDDataFrame:
                tempString = "D";
                if (thisFrame.hasBitrateSwitch()) tempString.append("B");       //bit rate switch (fast data phase)
                if (thisFrame.hasErrorStateIndicator()) tempString.append("E"); //sender was error passive
                break;
            case CommFrame::FrameType::FLEXRAYDataFrame:
                tempString = "F";
                if (thisFrame.isFlexRayNullFrame()) tempString.append("N");  //null frame: no valid data
                if (thisFrame.hasFlexRayCrcError()) tempString.append("!");  //the device found a CRC error
                break;
            case CommFrame::FrameType::LINDataFrame:
                tempString = "L";
                break;
            case CommFrame::FrameType::ErrorFrame:
                tempString = "E";
                break;
            case CommFrame::FrameType::RemoteRequestFrame:
                tempString = "R";
                break;
            case CommFrame::FrameType::InvalidFrame:
                tempString = "I";
                break;
            }
            if (thisFrame.hasExtendedFrameFormat()) tempString.append('X');
            return tempString;
        case Column::FrameCount:
            return QString::number(thisFrame.getFrameCount());
        case Column::Direction:
            if (thisFrame.isReceived()) return QString(tr("Rx"));
            return QString(tr("Tx"));
        case Column::Bus:
            return QString::number(thisFrame.getBus());
        case Column::Length:
            return QString::number(dataLen);
        case Column::ASCII:
            if (thisFrame.frameId() >= 0x7FFFFFF0ull)
            {
                tempString.append("MARK ");
                tempString.append(QString::number(thisFrame.frameId() & 0x7));
                return tempString;
            }
            if (thisFrame.isDataFrame()) { //CAN, CAN FD and FlexRay data frames
                if (dataLen < 0) dataLen = 0;
                //if (dLen > 8) dLen = 8;
                tempString.reserve(dataLen * 2);
                for (int i = 0; i < dataLen; i++)
                {
                    //0x20 through 0x7E are printable characters. Outside of that range they aren't. So use dots instead
                    const char byt = data[i] >= 0x20 && data[i] <= 0x7E ? char(data[i]) : '.';
                    tempString.append(QLatin1Char(byt));
                    if (!((i+1) % bytesPerLine) && (i != (dataLen - 1))) tempString.append("\n");
                }
            }
            if (thisFrame.frameType() == CommFrame::ErrorFrame)
            {
                 tempString = "ERROR";
            }
            return tempString;
        case Column::Data:
            if (dataLen < 0) dataLen = 0;
            //if (useHexMode) tempString.append("0x ");
            if (thisFrame.frameType() == CommFrame::RemoteRequestFrame) {
                return tempString;
            }
            if (useHexMode) tempString.reserve(dataLen * 3);
            for (int i = 0; i < dataLen; i++)
            {
                if (useHexMode) {
                    static constexpr char hex[] = "0123456789ABCDEF";
                    tempString.append(QLatin1Char(hex[data[i] >> 4]));
                    tempString.append(QLatin1Char(hex[data[i] & 0x0F]));
                }
                else tempString.append(QString::number(data[i], 10));
                if (!((i+1) % bytesPerLine) && (i != (dataLen - 1))) tempString.append("\n");
                else tempString.append(" ");
            }
            if (thisFrame.frameType() == thisFrame.ErrorFrame)
            {
                if (thisFrame.error() & thisFrame.TransmissionTimeoutError) tempString.append("\nTX Timeout");
                if (thisFrame.error() & thisFrame.LostArbitrationError) tempString.append("\nLost Arbitration");
                if (thisFrame.error() & thisFrame.ControllerError) tempString.append("\nController Error");
                if (thisFrame.error() & thisFrame.ProtocolViolationError) tempString.append("\nProtocol Violation");
                if (thisFrame.error() & thisFrame.TransceiverError) tempString.append("\nTransceiver Error");
                if (thisFrame.error() & thisFrame.MissingAcknowledgmentError) tempString.append("\nMissing ACK");
                if (thisFrame.error() & thisFrame.BusOffError) tempString.append("\nBus OFF");
                if (thisFrame.error() & thisFrame.BusError) tempString.append("\nBus ERR");
                if (thisFrame.error() & thisFrame.ControllerRestartError) tempString.append("\nController restart err");
                if (thisFrame.error() & thisFrame.UnknownError) tempString.append("\nUnknown error type");
            }
            //TODO: technically the actual returned bytes for an error frame encode some more info. Not interpreting it yet.

            //now, if we're supposed to interpret the data and the DBC handler is loaded then use it
            if ( (dbcHandler != nullptr) && interpretFrames && thisFrame.isDataFrame() )
            {
                DBC_MESSAGE *msg = dbcHandler->findMessage(thisFrame);
                if (msg != nullptr)
                {
                    tempString.append("   <" + msg->name + ">\n");
                    if (msg->comment.length() > 1) tempString.append(msg->comment + "\n");

                    QList<DBC_SIGNAL *> sigs = msg->sigHandler->getSignalsAsList();

                    for (int j = 0; j < msg->sigHandler->getCount(); j++)
                    {                        
                        QString sigString;
                        DBC_SIGNAL* sig = sigs[j];

                        if ( (sig->multiplexParent == nullptr) && sig->processAsText(thisFrame, sigString))
                        {
                            tempString.append(sigString);
                            tempString.append("\n");
                            if (sig->isMultiplexor)
                            {
                                qDebug() << "Multiplexor. Diving into the tree";
                                tempString.append(sig->processSignalTree(thisFrame));
                            }
                        }
                        else if (sig->isMultiplexed && overwriteDups) //wasn't in this exact frame but is in the message. Use cached value
                        {
                            bool isInteger = false;
                            if (sig->valType == UNSIGNED_INT || sig->valType == SIGNED_INT) isInteger = true;
                            tempString.append(sig->makePrettyOutput(sig->cachedValue.toDouble(), sig->cachedValue.toLongLong(), true, isInteger));
                            tempString.append("\n");
                        }
                    }
                }
            }
            return tempString;

        case Column::DataDec:
            if (!useHexAndDecMode)
                return tempString;

            if (dataLen < 0)
                dataLen = 0;

            if (thisFrame.frameType() == QCanBusFrame::RemoteRequestFrame)
                return tempString;

            for (int i = 0; i < dataLen; i++)
            {
                tempString.append(QString::number(data[i], 10));

                if (!((i+1) % bytesPerLine) && (i != (dataLen - 1)))
                    tempString.append("\n");
                else
                    tempString.append(" ");
            }
            return tempString;

            default:
            return tempString;
        }
    }

    return QVariant();
}

QVariant CommFrameModel::headerData(int section, Qt::Orientation orientation,
                                     int role) const
{
    if (role != Qt::DisplayRole)
        return QVariant();

    if (orientation == Qt::Horizontal)
    {
        switch (Column(section))
        {
        case Column::TimeStamp:
            if (overwriteDups) return QString(tr("Time Delta"));
            return QString(tr("Timestamp"));
        case Column::FrameId:
            return QString(tr("ID"));
        case Column::Type:
            return QString(tr("Type"));
        case Column::FrameCount:
            return QString(tr("Cnt"));
        case Column::Direction:
            return QString(tr("Dir"));
        case Column::Bus:
            return QString(tr("Bus"));
        case Column::Length:
            return QString(tr("Len"));
        case Column::ASCII:
            return QString(tr("ASCII"));
        case Column::Data:
            return QString(tr("Data"));
        case Column::DataDec:
            if(useHexAndDecMode)
                return QString(tr("DataDec"));
            else
                return QString("");
        default:
            return QString("");
        }
    }

    else
        return QString::number(section + 1);

    return QVariant();
}

bool CommFrameModel::any_filters_are_configured(void)
{
    for (auto const &val : std::as_const(filters))
    {
        if (val == true)
            continue;
        else
            return true;
    }
    return false;
}

bool CommFrameModel::any_busfilters_are_configured(void)
{
    for (auto const &val : std::as_const(busFilters))
    {
        if (val == true)
            continue;
        else
            return true;
    }
    return false;
}

bool CommFrameModel::any_dirfilters_are_configured(void)
{
    for (auto const &val : std::as_const(dirFilters))
        if (val == false) return true;
    return false;
}

bool CommFrameModel::any_lengthfilters_are_configured(void)
{
    for (auto const &val : std::as_const(lengthFilters))
        if (val == false) return true;
    return false;
}

// Returns true if the frame passes ALL active filters (ID, bus, type, dir, length, search).
// Uses value(key, true) for type/dir/length so unknown entries default to visible.
bool CommFrameModel::passesFrameFilters(const CommFrame &frame, bool unseen) const
{
    if (!filters.value((int)frame.frameId(), unseen)) return false;
    if (!busFilters.value((int)frame.getBus(), unseen)) return false;
    int dir = frame.isReceived() ? 1 : 0;
    if (!dirFilters.value(dir, true)) return false;
    if (!lengthFilters.value(frame.payload().length(), true)) return false;
    if (!m_searchFilter.isEmpty() &&
        !QString::number(frame.frameId(), 16).contains(m_searchFilter, Qt::CaseInsensitive))
        return false;
    return true;
}

quint64 CommFrameModel::changingKey(const CommFrame &frame) const
{
    quint64 key  = (quint64)(frame.frameId()         & 0x1FFFFFFF);        // bits  0-28: frame ID
    key         |= (quint64)((int)frame.frameType()  & 0x07)        << 29; // bits 29-31: frame type
    key         |= (quint64)(frame.isReceived() ? 1 : 0)           << 32; // bit  32:    direction
    key         |= (quint64)(frame.getBus()          & 0xFF)        << 33; // bits 33-40: bus
    key         |= (quint64)(frame.payload().length() & 0xFF)       << 41; // bits 41-48: length
    return key;
}

void CommFrameModel::setDirFilterState(int dir, bool state)
{
    if (!dirFilters.contains(dir)) return;
    dirFilters[dir] = state;
    sendRefresh();
}

void CommFrameModel::setLengthFilterState(int length, bool state)
{
    if (!lengthFilters.contains(length)) return;
    lengthFilters[length] = state;
    sendRefresh();
}

void CommFrameModel::setChangingOnly(bool state)
{
    changingOnly = state;
    lastSeenData.clear();
    sendRefresh();
}

const QMap<int, bool> *CommFrameModel::getDirFiltersReference() const
{
    return &dirFilters;
}

const QMap<int, bool> *CommFrameModel::getLengthFiltersReference() const
{
    return &lengthFilters;
}


void CommFrameModel::addFrame(const CommFrame& frame, bool autoRefresh = false)
{
    /*TODO: remove mutex */
    mutex.lock();
    CommFrame tempFrame;
    tempFrame = frame;

    tempFrame.setTimeStamp(CommFrame::TimeStamp(0, tempFrame.timeStamp().microSeconds() - timeOffset));

    lastUpdateNumFrames++;
    newFrameCount++;

    //if this ID isn't found in the filters list then add it and show it enabled by default
    if (!filters.contains(tempFrame.frameId()))
    {
        filters.insert(tempFrame.frameId(), true);
        needFilterRefresh = true;
    }

    //if this BusID isn't found in the busFilters list then add it and show it by default
    if (!busFilters.contains(tempFrame.getBus()))
    {
        // if there are any busFilters already configured, leave the new filter disabled
        if (any_busfilters_are_configured())
            busFilters.insert(tempFrame.getBus(), false);
        else
            busFilters.insert(tempFrame.getBus(), true);
        needFilterRefresh = true;
    }

    // Register direction in dirFilters
    {
        int dir = tempFrame.isReceived() ? 1 : 0;
        if (!dirFilters.contains(dir))
        {
            dirFilters.insert(dir, any_dirfilters_are_configured() ? false : true);
            needFilterRefresh = true;
        }
    }

    // Register payload length in lengthFilters
    {
        int len = tempFrame.payload().length();
        if (!lengthFilters.contains(len))
        {
            lengthFilters.insert(len, any_lengthfilters_are_configured() ? false : true);
            needFilterRefresh = true;
        }
    }

    if (!overwriteDups)
    {
        try
        {
            frames.append(tempFrame);

            if (passesFrameFilters(tempFrame))
            {
                bool show = true;
                if (changingOnly)
                {
                    quint64 ckey = changingKey(tempFrame);
                    if (lastSeenData.contains(ckey) && lastSeenData[ckey] == tempFrame.payload())
                        show = false;
                    else
                        lastSeenData[ckey] = tempFrame.payload();
                }
                if (show)
                {
                    if (autoRefresh) beginInsertRows(QModelIndex(), filteredFrames.count(), filteredFrames.count());
                    tempFrame.setFrameCount(1);
                    filteredFrames.append(tempFrame);
                    if (autoRefresh) endInsertRows();
                }
            }
        }
        catch (const std::exception& ex)
        {
            qDebug() << "addFrame failed to append. App is probably going to crash. frames.length(): " << frames.length() << " Exception: " << ex.what();
        }
    }
    else //yes, overwrite dups
    {
        bool found = false;
        bool dataChanged = true;
//        for (int i = 0; i < frames.count(); i++)
//        {
//            if ( (frames[i].frameId() == tempFrame.frameId()) && (frames[i].bus == tempFrame.bus) )
//            {
//                tempFrame.frameCount = frames[i].frameCount + 1;
//                tempFrame.timedelta = tempFrame.timeStamp().microSeconds() - frames[i].timeStamp().microSeconds();
//                frames.replace(i, tempFrame);
//                found = true;
//                break;
//            }
//        }
        for (int i = 0; i < filteredFrames.count(); i++)
        {
            if ( (filteredFrames[i].frameId() == tempFrame.frameId()) && (filteredFrames[i].getBus() == tempFrame.getBus()) )
            {
                tempFrame.setFrameCount(filteredFrames[i].getFrameCount() + 1);
                tempFrame.setTimeDelta(tempFrame.timeStamp().microSeconds() - filteredFrames[i].timeStamp().microSeconds());
                if (changingOnly)
                {
                    quint64 ckey = changingKey(tempFrame);
                    if (lastSeenData.contains(ckey) && lastSeenData[ckey] == tempFrame.payload())
                        dataChanged = false;
                    else
                        lastSeenData[ckey] = tempFrame.payload();
                }
                if (dataChanged)
                    filteredFrames.replace(i, tempFrame);
                found = true;
                break;
            }
        }
        frames.append(tempFrame);
        if (!found)
        {
            //frames.append(tempFrame);
            if (passesFrameFilters(tempFrame))
            {
                if (changingOnly)
                    lastSeenData[changingKey(tempFrame)] = tempFrame.payload();
                if (autoRefresh) beginInsertRows(QModelIndex(), filteredFrames.count(), filteredFrames.count());
                tempFrame.setFrameCount(1);
                tempFrame.setTimeDelta(0);
                filteredFrames.append(tempFrame);
                if (autoRefresh) endInsertRows();
            }
        }
        else if (dataChanged)
        {
            for (int j = 0; j < filteredFrames.count(); j++)
            {
                if ( (filteredFrames[j].frameId() == tempFrame.frameId()) && (filteredFrames[j].getBus() == tempFrame.getBus()) )
                {
                    if (autoRefresh) beginResetModel();
                    filteredFrames.replace(j, tempFrame);
                    if (autoRefresh) endResetModel();
                }
            }
        }
    }

    mutex.unlock();
}


void CommFrameModel::addFrames(const CANConnection*, const QVector<CommFrame>& pFrames)
{
    // Check before each append: a single large batch or a GUI pause can exceed
    // the preallocated capacity. QVector's grown capacity is not the user limit.
    const qsizetype limit = qMax(qsizetype(1), qsizetype(preallocSize));
    auto trim = [&](QVector<CommFrame> &list) {
        if (list.size() >= limit)
        {
            mutex.lock();
            list.remove(0, qMax(list.size() - limit + 1, qMax(qsizetype(1), limit / 20)));
            mutex.unlock();
        }
    };
    liveFrames = true; // issue #4 7552123787 item 6
    foreach(const CommFrame& frame, pFrames)
    {
        trim(frames);
        trim(filteredFrames);
        addFrame(frame);
    }
    emit framesAdded(int(qMin(pFrames.size(), frames.size())));
    if (overwriteDups) //if in overwrite mode we'll update every time frames come in
    {
        beginResetModel();
        endResetModel();
    }
}

void CommFrameModel::sendRefresh()
{
    qDebug() << "Sending mass refresh";    

    if(overwriteDups)
    {
        recalcOverwrite();
    }
    else
    {
        QVector<CommFrame> tempContainer;
        int count = frames.count();
        for (int i = 0; i < count; i++)
        {
            if (passesFrameFilters(frames[i]))
            {
                tempContainer.append(frames[i]);
            }
        }

        if (changingOnly)
        {
            QVector<CommFrame> changingFiltered;
            QHash<quint64, QByteArray> newSeen;
            for (const CommFrame &f : tempContainer)
            {
                quint64 ckey = changingKey(f);
                if (!newSeen.contains(ckey) || newSeen[ckey] != f.payload())
                {
                    newSeen[ckey] = f.payload();
                    changingFiltered.append(f);
                }
            }
            tempContainer = changingFiltered;
            lastSeenData = newSeen;
        }

        mutex.lock();
        beginResetModel();
        filteredFrames.clear();
        reserveAgain(filteredFrames); // issue #15: while empty, then the frames (it used to reserve after them)
        filteredFrames.append(tempContainer);
        lastUpdateNumFrames = 0;
        newFrameCount = 0;
        endResetModel();
        mutex.unlock();
    }
}

void CommFrameModel::sendRefresh(int pos)
{
    beginInsertRows(QModelIndex(), pos, pos);
    endInsertRows();
}

//issue a refresh for the last num entries in the model.
//used by the serial worker to do batch updates so it doesn't
//have to send thousands of messages per second
int CommFrameModel::sendBulkRefresh()
{
    //int num = filteredFrames.count() - lastUpdateNumFrames;
    if (lastUpdateNumFrames <= 0) return 0;

    if (lastUpdateNumFrames == 0 && !overwriteDups) return 0;
    //if (filteredFrames.count() == 0) return 0;

    //qDebug() << "Bulk refresh of " << lastUpdateNumFrames;

    beginResetModel();
    endResetModel();

    int num = lastUpdateNumFrames;
    lastUpdateNumFrames = 0;

    return num;
}

int CommFrameModel::takeNewFrameCount()
{
    const int num = newFrameCount;
    newFrameCount = 0;
    return num;
}

void CommFrameModel::clearFrames()
{
    mutex.lock();
    this->beginResetModel();
    frames.clear();
    filteredFrames.clear();
    if(filtersPersistDuringClear == false)
    {
        filters.clear();
        busFilters.clear();
        dirFilters.clear();
        lengthFilters.clear();
    }
    lastSeenData.clear();
    reserveAgain(frames); // issue #15
    reserveAgain(filteredFrames);
    liveFrames = false;
    this->endResetModel();
    lastUpdateNumFrames = 0;
    newFrameCount = 0;
    mutex.unlock();

    emit updatedFiltersList();
}

/*
 * Since the getListReference function returns readonly
 * you can't insert frames with it. Instead this function
 * allows for a mass import of frames into the model
 */
void CommFrameModel::insertFrames(const QVector<CommFrame> &newFrames)
{
    //not resetting the model here because the serial worker automatically does a bulk refresh every 1/4 second
    //and that refresh will cause the view to update. If you do both it usually ends up thinking you have
    //double the number of frames.
    //beginResetModel();
    mutex.lock();
    liveFrames = false; // issue #4 7552123787 item 6: a loaded or cropped list is shown whole
    // int insertedFiltered = 0;
    for (int i = 0; i < newFrames.count(); i++)
    {
        frames.append(newFrames[i]);
        if (!filters.contains(newFrames[i].frameId()))
        {
            filters.insert(newFrames[i].frameId(), true);
            needFilterRefresh = true;
        }
        if (filters[newFrames[i].frameId()])
        {
            busFilters.insert(newFrames[i].getBus(), true);
            needFilterRefresh = true;
        }
        {
            int dir = newFrames[i].isReceived() ? 1 : 0;
            if (!dirFilters.contains(dir)) { dirFilters.insert(dir, true); needFilterRefresh = true; }
            int len = newFrames[i].payload().length();
            if (!lengthFilters.contains(len)) { lengthFilters.insert(len, true); needFilterRefresh = true; }
        }
        if (passesFrameFilters(newFrames[i]))
        {
            // insertedFiltered++;
            filteredFrames.append(newFrames[i]);
        }
    }
    lastUpdateNumFrames = newFrames.count();
    newFrameCount = newFrames.count();
    mutex.unlock();
    //endResetModel();
    //beginInsertRows(QModelIndex(), filteredFrames.count() + 1, filteredFrames.count() + insertedFiltered);
    //endInsertRows();
    if (needFilterRefresh) emit updatedFiltersList();
}

int CommFrameModel::getIndexFromTimeID(unsigned int ID, double timestamp)
{
    int bestIndex = -1;
    int64_t intTimeStamp = static_cast<int64_t> (timestamp * 1000000l);
    for (int i = 0; i < frames.count(); i++)
    {
        if ((frames[i].frameId() == ID))
        {
            if (frames[i].timeStamp().microSeconds() <= intTimeStamp) bestIndex = i;
            else break; //drop out of loop as soon as we pass the proper timestamp
        }
    }
    return bestIndex;
}

void CommFrameModel::loadFilterFile(QString filename)
{
    QFile *inFile = new QFile(filename);
    QByteArray line;
    int ID;

    if (!inFile->open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    filters.clear();
    busFilters.clear();
    dirFilters.clear();
    lengthFilters.clear();

    while (!inFile->atEnd()) {
        line = inFile->readLine().simplified();
        if (line.length() > 2)
        {
            QList<QByteArray> tokens = line.split(',');
            QByteArray prefix = tokens[0].toUpper();
            if (prefix == "BUS" && tokens.size() >= 3) {
                busFilters.insert(tokens[1].toInt(), tokens[2].toUpper() == "T");
            } else if (prefix == "DIR" && tokens.size() >= 3) {
                dirFilters.insert(tokens[1].toInt(), tokens[2].toUpper() == "T");
            } else if (prefix == "LEN" && tokens.size() >= 3) {
                lengthFilters.insert(tokens[1].toInt(), tokens[2].toUpper() == "T");
            } else if (prefix == "CHANGINGONLY") {
                // handled via QSettings now; skip
            } else {
                ID = tokens[0].toInt(nullptr, 16);
                if (tokens[1].toUpper() == "T") filters.insert(ID, true);
                    else filters.insert(ID, false);
            }
        }
    }
    inFile->close();

    sendRefresh();

    emit updatedFiltersList();
}

void CommFrameModel::saveFilterFile(QString filename)
{
    QFile *outFile = new QFile(filename);

    if (!outFile->open(QIODevice::WriteOnly | QIODevice::Text))
        return;

    QMap<int, bool>::const_iterator it;
    for (it = filters.cbegin(); it != filters.cend(); ++it)
    {
        outFile->write(QString::number(it.key(), 16).toUtf8());
        outFile->putChar(',');
        if (it.value()) outFile->putChar('T');
            else outFile->putChar('F');
        outFile->write("\n");
    }
    for (it = busFilters.cbegin(); it != busFilters.cend(); ++it)
        outFile->write(QString("BUS,%1,%2\n").arg(it.key()).arg(it.value() ? "T" : "F").toUtf8());
    for (it = dirFilters.cbegin(); it != dirFilters.cend(); ++it)
        outFile->write(QString("DIR,%1,%2\n").arg(it.key()).arg(it.value() ? "T" : "F").toUtf8());
    for (it = lengthFilters.cbegin(); it != lengthFilters.cend(); ++it)
        outFile->write(QString("LEN,%1,%2\n").arg(it.key()).arg(it.value() ? "T" : "F").toUtf8());
    outFile->close();
}

bool CommFrameModel::getChangingOnly() const
{
    return changingOnly;
}

bool CommFrameModel::needsFilterRefresh()
{
    bool temp = needFilterRefresh;
    needFilterRefresh = false;
    return temp;
}

/*
 *This used to not be const correct but it is now. So, there's little harm in
 * allowing external code to peek at our frames. There's just no touching.
 * This ability to get a direct read-only reference speeds up a variety of
 * external code that needs to access frames directly and doesn't care about
 * this model's normal output mechanism.
 */
const QVector<CommFrame>* CommFrameModel::getListReference() const
{
    return &frames;
}

const QVector<CommFrame>* CommFrameModel::getFilteredListReference() const
{
    return &filteredFrames;
}

const QMap<int, bool>* CommFrameModel::getFiltersReference() const
{
    return &filters;
}

const QMap<int, bool>* CommFrameModel::getBusFiltersReference() const
{
    return &busFilters;
}

CommFrameModel::FrameKind CommFrameModel::frameKind(const CommFrame &frame)
{
    switch (frame.frameType())
    {
    case CommFrame::ErrorFrame:
    case CommFrame::RemoteRequestFrame:
    case CommFrame::InvalidFrame:
        return FrameKind::Unusual;
    case CommFrame::CANDataFrame:
    case CommFrame::CANFDDataFrame:
        if (!DiagnosticIds::isDiagnostic(frame.frameId(), frame.hasExtendedFrameFormat())) return FrameKind::Normal;
        if (!frame.isReceived()) return FrameKind::DiagnosticSent;
        return DiagnosticIds::isDiagnosticResponse(frame.frameId(), frame.hasExtendedFrameFormat()) ? FrameKind::DiagnosticAnswer
                                                                                                     : FrameKind::DiagnosticRequest;
    default:
        return FrameKind::Normal;
    }
}

CommFrameLiveView::CommFrameLiveView(QObject *parent) : QAbstractProxyModel(parent), mBlinkTimer(new QTimer(this))
{
    mBlinkTimer->setObjectName(QStringLiteral("blinkTimer"));
    mBlinkTimer->setInterval(BlinkTickMs);
    connect(mBlinkTimer, &QTimer::timeout, this, &CommFrameLiveView::blinkTick);
}

void CommFrameLiveView::setSourceModel(QAbstractItemModel *source)
{
    beginResetModel();
    if (!answerWindowMs) answerWindowMs = DiagnosticSettings::load().isotpResponseWindowMs; // issue #23
    if (sourceModel()) disconnect(sourceModel(), nullptr, this, nullptr);
    QAbstractProxyModel::setSourceModel(source);
    if (source)
    {
        // Any change of the model's rows or columns is a reset here, but for the live rows, which
        // change by themselves (refreshLive).
        const auto begin = [this] { if (!mLive) beginResetModel(); };
        const auto end = [this] { sourceChanged(); };
        connect(source, &QAbstractItemModel::modelAboutToBeReset, this, begin);
        connect(source, &QAbstractItemModel::modelReset, this, end);
        connect(source, &QAbstractItemModel::layoutAboutToBeChanged, this, begin);
        connect(source, &QAbstractItemModel::layoutChanged, this, end);
        connect(source, &QAbstractItemModel::rowsAboutToBeInserted, this, begin);
        connect(source, &QAbstractItemModel::rowsInserted, this, end);
        connect(source, &QAbstractItemModel::rowsAboutToBeRemoved, this, begin);
        connect(source, &QAbstractItemModel::rowsRemoved, this, end);
        connect(source, &QAbstractItemModel::rowsAboutToBeMoved, this, begin);
        connect(source, &QAbstractItemModel::rowsMoved, this, end);
        connect(source, &QAbstractItemModel::columnsAboutToBeInserted, this, begin);
        connect(source, &QAbstractItemModel::columnsInserted, this, end);
        connect(source, &QAbstractItemModel::columnsAboutToBeRemoved, this, begin);
        connect(source, &QAbstractItemModel::columnsRemoved, this, end);
        connect(source, &QAbstractItemModel::columnsAboutToBeMoved, this, begin);
        connect(source, &QAbstractItemModel::columnsMoved, this, end);
        connect(source, &QAbstractItemModel::dataChanged, this,
                [this](const QModelIndex &topLeft, const QModelIndex &bottomRight, const QList<int> &roles) {
            if (!mLive) emit dataChanged(mapFromSource(topLeft), mapFromSource(bottomRight), roles);
        });
        connect(source, &QAbstractItemModel::headerDataChanged, this, [this](Qt::Orientation orientation, int firstSection, int lastSection) {
            if (orientation == Qt::Horizontal || !mLive) emit headerDataChanged(orientation, firstSection, lastSection);
        });
        if (auto *model = qobject_cast<CommFrameModel *>(source))
            connect(model, &CommFrameModel::framesAdded, this, [this, model](int count) {
                const QVector<CommFrame> &list = *model->getListReference();
                const qint64 at = now();
                for (qsizetype i = list.size() - count; i < list.size(); ++i) take(list.at(i), at);
            });
    }
    mIds.clear(); mNew.clear(); mOrder.clear(); mRows.clear();
    mOurRequests.clear(); mTheirRequests.clear();
    mSendStartMs = 0;
    mLive = frames() && frames()->holdsLiveFrames() && !frames()->overwrites();
    endResetModel();
}

quint64 CommFrameLiveView::keyOf(const CommFrame &frame)
{
    return quint64(quint32(frame.frameId())) | quint64(frame.frameType() & 0xF) << 32 | quint64(frame.isReceived()) << 36 |
           quint64(frame.hasExtendedFrameFormat()) << 37 | quint64(frame.getBus() & 0xFF) << 38;
}

qint64 CommFrameLiveView::now() const
{
    return nowMs ? nowMs() : QDateTime::currentMSecsSinceEpoch();
}

CommFrameLiveView::Answer CommFrameLiveView::answerOf(quint32 id, qint64 at) const
{
    const auto fits = [this, id, at](const QHash<quint32, qint64> &requests) {
        for (auto it = requests.cbegin(); it != requests.cend(); ++it)
            if (at - it.value() <= answerWindowMs && DiagnosticIds::answerIdFits(it.key(), id) == DiagnosticIds::Pair::Known)
                return true;
        return false;
    };
    if (!fits(mOurRequests)) return Answer::Others;
    return fits(mTheirRequests) ? Answer::Shared : Answer::Ours;
}

void CommFrameLiveView::take(const CommFrame &frame, qint64 at)
{
    // Issue #23 7803210799: a request (or flow control) this program sent, or another device's
    // request, opens the response window for the answers that fit it.
    Answer answer = Answer::None;
    switch (CommFrameModel::frameKind(frame)) {
    case CommFrameModel::FrameKind::DiagnosticSent: mOurRequests.insert(frame.frameId(), at); break;
    case CommFrameModel::FrameKind::DiagnosticRequest: mTheirRequests.insert(frame.frameId(), at); break;
    case CommFrameModel::FrameKind::DiagnosticAnswer: {
        // A consecutive frame goes on with the answer its first frame began; an ECU's "response
        // pending" (7F xx 78) starts the window again for the requests it fits, as in the ISO-TP handler.
        const QByteArray &bytes = frame.payload();
        const auto before = mIds.constFind(keyOf(frame));
        const bool consecutive = !bytes.isEmpty() && (quint8(bytes.at(0)) >> 4) == 2 && before != mIds.cend()
                              && (before->answer == Answer::Ours || before->answer == Answer::Shared);
        answer = consecutive ? before->answer : answerOf(frame.frameId(), at);
        const bool pending = bytes.size() >= 4 && (quint8(bytes.at(0)) >> 4) == 0 && quint8(bytes.at(1)) == 0x7F
                          && quint8(bytes.at(3)) == 0x78;
        if (pending && answer != Answer::Others)
            for (QHash<quint32, qint64> *requests : {&mOurRequests, &mTheirRequests})
                for (auto it = requests->begin(); it != requests->end(); ++it)
                    if (at - it.value() <= answerWindowMs
                        && DiagnosticIds::answerIdFits(it.key(), frame.frameId()) == DiagnosticIds::Pair::Known)
                        it.value() = at;
        break;
    }
    default: break;
    }
    const quint64 key = keyOf(frame);
    const auto known = mIds.find(key);
    if (known == mIds.end()) {
        mIds.insert(key, {frame, at, at, 0, QList<qint64>(frame.payload().size(), at), QList<qint64>(frame.payload().size(), 0),
                          answer});
        mNew.append(key);
        if (!frame.isReceived()) mSendStartMs = at; // this program starts sending an ID
        return;
    }
    Row &row = known.value();
    const QByteArray before = row.frame.payload(), bytes = frame.payload();
    if (before == bytes && frames() && frames()->getChangingOnly()) return; // "changing only": as if it had not come
    if (row.stopped(at)) {
        if (!row.frame.isReceived()) mSendStartMs = at; // sending it again after it had stopped
        row.firstMs = at;
        row.appeared = true; // savvycan-cap#7 7836529139: it blinks as a new ID
        row.changedMs = QList<qint64>(bytes.size(), at);
        row.markedMs = QList<qint64>(bytes.size(), 0);
    } else if (before != bytes) {
        row.changedMs.resize(bytes.size());
        row.markedMs.resize(bytes.size());
        for (qsizetype i = 0; i < bytes.size(); ++i) {
            if (i < before.size() && before.at(i) == bytes.at(i)) continue;
            if (at - row.changedMs.at(i) >= StillMs) row.markedMs[i] = at;
            row.changedMs[i] = at;
        }
    }
    row.gapMs = at - row.lastMs;
    row.lastMs = at;
    row.frame = frame;
    row.answer = answer;
}

void CommFrameLiveView::addSent(const CommFrame &frame)
{
    const CommFrameModel *model = frames();
    if (!model || (!model->holdsLiveFrames() && model->getListReference()->size() > 0)) return; // a loaded file is shown
    take(frame, now());
    if (mLive || model->overwrites()) return;
    beginResetModel(); // the first frames on the bus are our own
    mRows = shown();
    mLive = true;
    startBlinks();
    endResetModel();
}

QList<quint64> CommFrameLiveView::shown()
{
    // Issue #23 7803391034: one list in the order the IDs first appeared, the first on top; the IDs
    // that appeared since the last refresh go at the bottom, in the order they came.
    mOrder += mNew;
    mNew.clear();
    QList<quint64> rows;
    const CommFrameModel *model = frames();
    for (quint64 key : std::as_const(mOrder)) {
        const Row &row = *mIds.constFind(key);
        const CommFrame &frame = row.frame;
        if (!frame.isReceived() ? !mShowSent : mOnlySent || (mOnlyNew && !newSinceSending(row))) continue;
        if (model && model->passesFrameFilters(frame, !frame.isReceived())) rows.append(key);
    }
    return rows;
}

void CommFrameLiveView::setShowSent(bool show)
{
    mShowSent = show;
    refreshLive();
}

void CommFrameLiveView::setOnlyNewSinceSending(bool only)
{
    mOnlyNew = only;
    refreshLive();
}

void CommFrameLiveView::setOnlySent(bool only)
{
    mOnlySent = only;
    refreshLive();
}

void CommFrameLiveView::refreshLive()
{
    if (!mLive) return;
    // The order of the keys both have is the same in both, so rows only go and come.
    const QList<quint64> next = shown();
    const QSet<quint64> keep(next.begin(), next.end());
    for (int row = int(mRows.size()) - 1; row >= 0; --row) {
        if (keep.contains(mRows.at(row))) continue;
        beginRemoveRows(QModelIndex(), row, row);
        mRows.removeAt(row);
        endRemoveRows();
    }
    for (int row = 0; row < next.size(); ++row) {
        if (row < mRows.size() && mRows.at(row) == next.at(row)) continue;
        int last = row; // those that come in together
        while (last + 1 < next.size() && (row >= mRows.size() || next.at(last + 1) != mRows.at(row))) ++last;
        beginInsertRows(QModelIndex(), row, last);
        for (int i = row; i <= last; ++i) mRows.insert(i, next.at(i));
        endInsertRows();
        row = last;
    }
    startBlinks();
    if (!mRows.isEmpty()) emit dataChanged(index(0, 0), index(int(mRows.size()) - 1, columnCount() - 1));
}

// savvycan-cap#7 7836529139: a new ID's row on, off, on; after that, the Time cell after a later frame.
int CommFrameLiveView::blinkOf(const Row &row, qint64 at)
{
    if (row.blinkMs && at >= row.blinkMs && at - row.blinkMs < 3 * AppearBlinkMs)
        return (at - row.blinkMs) / AppearBlinkMs == 1 ? NotBlue : RowBlue; // on, off, on
    return row.timeBlinkMs && at >= row.timeBlinkMs && at - row.timeBlinkMs < NewFrameMs ? TimeBlue : NotBlue;
}

bool CommFrameLiveView::blinking(const Row &row, qint64 at)
{
    return (row.blinkMs && at >= row.blinkMs && at - row.blinkMs < 3 * AppearBlinkMs)
        || (row.timeBlinkMs && at >= row.timeBlinkMs && at - row.timeBlinkMs < NewFrameMs);
}

// At a refresh, which repaints every row: an ID that appeared (or came back) since the last one starts
// its row's blink, one with a later frame its Time cell's; the timer goes on while any blinks.
void CommFrameLiveView::startBlinks()
{
    const qint64 at = now();
    bool any = false;
    for (Row &row : mIds) {
        if (row.appeared) {
            row.appeared = false;
            row.blinkMs = at;
            row.timeBlinkMs = 0;
        } else if (row.lastMs != row.shownMs) {
            row.timeBlinkMs = at;
        }
        row.shownMs = row.lastMs;
        row.painted = blinkOf(row, at);
        any = any || blinking(row, at);
    }
    if (any && !mBlinkTimer->isActive()) mBlinkTimer->start();
}

// Between refreshes: only the cells whose blue went on or off, all in one repaint (the Time cells, or
// the whole rows when a row's blue changed); it stops when nothing blinks any more.
void CommFrameLiveView::blinkTick()
{
    const qint64 at = now();
    bool any = false, whole = false;
    int first = -1, last = -1;
    for (int i = 0; mLive && i < mRows.size(); ++i) {
        const auto found = mIds.find(mRows.at(i));
        if (found == mIds.end()) continue;
        Row &row = found.value();
        any = any || blinking(row, at);
        const int blink = blinkOf(row, at);
        if (blink == row.painted) continue;
        whole = whole || ((blink | row.painted) & RowBlue);
        row.painted = blink;
        if (first < 0) first = i;
        last = i;
    }
    if (!any) mBlinkTimer->stop();
    if (first < 0) return;
    const int time = int(Column::TimeStamp);
    emit dataChanged(index(first, whole ? 0 : time), index(last, whole ? columnCount() - 1 : time),
                     {Qt::BackgroundRole, Qt::ForegroundRole});
}

void CommFrameLiveView::sourceChanged()
{
    const CommFrameModel *model = frames();
    const bool live = model && model->holdsLiveFrames() && !model->overwrites();
    const bool forget = !model || !model->holdsLiveFrames(); // cleared, or a file was loaded
    if (mLive && live) { refreshLive(); return; } // the model's refresh, or its filters
    if (mLive) beginResetModel();
    if (forget) {
        mIds.clear(); mNew.clear(); mOrder.clear(); mSendStartMs = 0;
        mOurRequests.clear(); mTheirRequests.clear();
        answerWindowMs = DiagnosticSettings::load().isotpResponseWindowMs; // issue #23: a changed setting from the next list on
    }
    mRows = live ? shown() : QList<quint64>();
    mLive = live;
    if (live) startBlinks();
    endResetModel();
}

const CommFrame *CommFrameLiveView::frameAt(const QModelIndex &index) const
{
    if (!index.isValid()) return nullptr;
    if (mLive) return index.row() < mRows.size() ? &mIds.constFind(mRows.at(index.row()))->frame : nullptr;
    const QVector<CommFrame> *list = frames() ? frames()->getFilteredListReference() : nullptr;
    return list && index.row() < list->size() ? &list->at(index.row()) : nullptr;
}

int CommFrameLiveView::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid() || !sourceModel()) return 0;
    return mLive ? int(mRows.size()) : sourceModel()->rowCount();
}

QModelIndex CommFrameLiveView::index(int row, int column, const QModelIndex &parent) const
{
    if (parent.isValid() || row < 0 || row >= rowCount() || column < 0 || column >= columnCount()) return QModelIndex();
    return createIndex(row, column);
}

int CommFrameLiveView::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() || !sourceModel() ? 0 : sourceModel()->columnCount();
}

QModelIndex CommFrameLiveView::mapToSource(const QModelIndex &proxyIndex) const
{
    if (!proxyIndex.isValid() || !sourceModel() || mLive) return QModelIndex();
    return sourceModel()->index(proxyIndex.row(), proxyIndex.column());
}

QModelIndex CommFrameLiveView::mapFromSource(const QModelIndex &sourceIndex) const
{
    if (!sourceIndex.isValid()) return QModelIndex();
    if (!mLive) return index(sourceIndex.row(), sourceIndex.column());
    const QVector<CommFrame> *list = frames()->getFilteredListReference();
    return sourceIndex.row() < list->size() ? index(int(mRows.indexOf(keyOf(list->at(sourceIndex.row())))), sourceIndex.column())
                                            : QModelIndex();
}

Qt::ItemFlags CommFrameLiveView::flags(const QModelIndex &index) const
{
    return mLive ? QAbstractItemModel::flags(index) : QAbstractProxyModel::flags(index);
}

QVariant CommFrameLiveView::data(const QModelIndex &index, int role) const
{
    if (!mLive) return QAbstractProxyModel::data(index, role);
    if (!index.isValid() || index.row() >= mRows.size()) return QVariant();
    const Row &row = *mIds.constFind(mRows.at(index.row()));
    const Column column = Column(index.column());
    const qint64 at = now();
    // savvycan-cap#7 7836529139: the row blinks light blue twice when its ID appears (or comes back);
    // after that, a later frame makes only its Time cell light blue for a moment (blinkOf).
    const int blink = blinkOf(row, at);
    const bool blue = (blink & RowBlue) || ((blink & TimeBlue) && column == Column::TimeStamp);
    if (role == Qt::DisplayRole && column == Column::TimeStamp) {
        const auto clock = [](qint64 ms) { return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("HH:mm:ss")); };
        return QString(clock(row.firstMs) + QStringLiteral(" – ") + clock(row.lastMs));
    }
    if (role == ChangedBytesRole) {
        if (column != Column::Data) return QVariant();
        QBitArray marked(row.markedMs.size());
        for (qsizetype i = 0; i < row.markedMs.size(); ++i)
            if (row.markedMs.at(i) && at - row.markedMs.at(i) < ChangedMs) marked.setBit(i);
        return marked;
    }
    // Issue #23 7803210799: whom a diagnostic answer answers (answerOf), in its Dir text and tooltip.
    if (role == Qt::ToolTipRole && row.answer != Answer::None)
        return row.answer == Answer::Ours ? tr("Answer to a request this program sent")
             : row.answer == Answer::Shared ? tr("Answer to a request this program sent; another device asked the same ECU "
                                                 "in that time, so it may be its answer too")
                                            : tr("Answer to another device's request (it fits no request this program sent)");
    if (role == Qt::DisplayRole && column == Column::Direction && row.answer == Answer::Shared) return tr("Rx ?");
    const QVariant value = frames()->frameData(row.frame, index.row(), column, role);
    if (role == Qt::BackgroundRole)
        return blue ? QVariant(newFrameColor()) : newSinceSending(row) ? QVariant(newSinceSendingColor()) : value;
    if (role == Qt::ForegroundRole) {
        const bool others = row.answer == Answer::Others; // shown as any frame of another device
        const bool plain = others || CommFrameModel::frameKind(row.frame) == CommFrameModel::FrameKind::Normal;
        QColor text = plain && !row.frame.isReceived() ? CommFrameModel::sentColor() // every frame this program sends
                    : plain && blue ? QColor(Qt::black) // readable on the light blue in a dark theme too (only where it is blue)
                    : others ? QApplication::palette().color(QPalette::WindowText) : value.value<QColor>();
        if (row.stopped(at)) {
            const QColor base = QApplication::palette().color(QPalette::Base);
            const auto mix = [](int a, int b) { return (a + b) / 2; };
            text = QColor(mix(text.red(), base.red()), mix(text.green(), base.green()), mix(text.blue(), base.blue()));
        }
        return text;
    }
    return value;
}

QVariant CommFrameLiveView::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (!sourceModel()) return QVariant();
    if (mLive && orientation == Qt::Horizontal && role == Qt::DisplayRole && Column(section) == Column::TimeStamp)
        return tr("First – last seen");
    if (mLive && orientation == Qt::Vertical) return role == Qt::DisplayRole ? QVariant(section + 1) : QVariant();
    return sourceModel()->headerData(section, orientation, role);
}

void ChangedBytesDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QBitArray changed = index.data(CommFrameLiveView::ChangedBytesRole).toBitArray();
    if (changed.count(true) == 0) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }
    // savvycan-cap#7: the marks go under the text, which keeps its colour (drawn over it, they tinted it):
    // the cell's background, then the marks, then the cell without its background. The text's first
    // words (left, from the top) are the bytes.
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QStyle *style = opt.widget ? opt.widget->style() : QApplication::style();
    if (opt.backgroundBrush.style() != Qt::NoBrush) {
        painter->save();
        painter->setBrushOrigin(opt.rect.topLeft());
        painter->fillRect(opt.rect, opt.backgroundBrush);
        painter->restore();
    }
    const QRect area = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget);
    const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, opt.widget) + 1;
    const QFontMetrics metrics(opt.font);
    painter->save();
    painter->setClipRect(option.rect);
    int byte = 0, y = area.top();
    const QStringList lines = index.data(Qt::DisplayRole).toString().split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        for (int from = 0; from < line.size() && byte < changed.size(); ++byte) {
            int to = int(line.indexOf(QLatin1Char(' '), from));
            if (to < 0) to = int(line.size());
            if (changed.testBit(byte))
                painter->fillRect(QRect(area.left() + margin + metrics.horizontalAdvance(line.left(from)) - 1, y,
                                        metrics.horizontalAdvance(line.mid(from, to - from)) + 2, metrics.height()),
                                  QColor(0x21, 0x96, 0xf3, 0x55));
            from = to + 1;
        }
        if (byte >= changed.size()) break;
        y += metrics.lineSpacing();
    }
    painter->restore();
    opt.backgroundBrush = QBrush();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);
}
