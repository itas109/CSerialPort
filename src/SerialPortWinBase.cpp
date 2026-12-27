#include "CSerialPort/SerialPortWinBase.h"
#include "CSerialPort/ibuffer.hpp"
#include "CSerialPort/ilog.hpp"

#ifdef UNICODE
static wchar_t *CharToWChar(wchar_t *dest, const char *str)
{
    if (nullptr == str)
    {
        return nullptr;
    }

    int len = MultiByteToWideChar(CP_ACP, 0, str, -1, nullptr, 0); // get char length
    MultiByteToWideChar(CP_ACP, 0, str, -1, dest, len);            // CP_UTF8

    return dest;
}
#endif

CSerialPortWinBase::CSerialPortWinBase()
    : CSerialPortWinBase("")
{
}

CSerialPortWinBase::CSerialPortWinBase(const char *portName)
    : CSerialPortAsyncBase(portName)
    , m_eventMask(0)
    , m_overlapMonitor()
    , m_overlapRead()
    , m_overlapWrite()
{
    memset(&m_overlapMonitor, 0, sizeof(m_overlapMonitor));
    m_overlapMonitor.hEvent = CreateEvent(nullptr, true, false, nullptr);

    memset(&m_overlapRead, 0, sizeof(m_overlapRead));
    m_overlapRead.hEvent = CreateEvent(nullptr, true, false, nullptr);

    memset(&m_overlapWrite, 0, sizeof(m_overlapWrite));
    m_overlapWrite.hEvent = CreateEvent(nullptr, true, false, nullptr);
}

CSerialPortWinBase::~CSerialPortWinBase()
{
    if (isOpen())
    {
        closePort();
    }

    if (nullptr != m_overlapMonitor.hEvent)
    {
        CloseHandle(m_overlapMonitor.hEvent);
        m_overlapMonitor.hEvent = nullptr;
    }

    if (nullptr != m_overlapRead.hEvent)
    {
        CloseHandle(m_overlapRead.hEvent);
        m_overlapRead.hEvent = nullptr;
    }

    if (nullptr != m_overlapWrite.hEvent)
    {
        CloseHandle(m_overlapWrite.hEvent);
        m_overlapWrite.hEvent = nullptr;
    }
}

bool CSerialPortWinBase::openPort()
{
    itas109::IScopedLock lock(m_mutex);

    LOG_INFO("portName: %s, baudRate: %d, dataBit: %d, parity: %d, stopBit: %d, flowControl: %d, mode: %s, readBufferSize:%u(%u), readIntervalTimeoutMS: %u, minByteReadNotify: %u, byteReadBufferFullNotify: %u",
             m_portName, m_baudRate, m_dataBits, m_parity, m_stopbits, m_flowControl, m_operateMode == itas109::AsynchronousOperate ? "async" : "sync", m_readBufferSize, p_readBuffer->getBufferSize(), m_readIntervalTimeoutMS, m_minByteReadNotify, m_byteReadBufferFullNotify);

    bool bRet = false;

    TCHAR *tcPortName = nullptr;
    char portName[256] = "\\\\.\\";                    // support COM10 above \\\\.\\COM10
    itas109::IUtils::strncat(portName, m_portName, 7); // COM254

#ifdef UNICODE
    wchar_t wstr[256];
    tcPortName = CharToWChar(wstr, portName);
#else
    tcPortName = portName;
#endif
    unsigned long configSize = sizeof(COMMCONFIG);
    COMMCONFIG comConfigure;
    comConfigure.dwSize = configSize;

    DWORD dwFlagsAndAttributes = 0;
    if (m_operateMode == itas109::/*OperateMode::*/ AsynchronousOperate)
    {
        dwFlagsAndAttributes += FILE_FLAG_OVERLAPPED;
    }

    if (!isOpen())
    {
        // get a handle to the port
        m_handle = CreateFile(tcPortName,                   // communication port string (COMX)
                              GENERIC_READ | GENERIC_WRITE, // read/write types
                              0,                            // comm devices must be opened with exclusive access
                              nullptr,                      // no security attributes
                              OPEN_EXISTING,                // comm devices must use OPEN_EXISTING
                              dwFlagsAndAttributes,         // Async I/O or sync I/O
                              nullptr);

        if (m_handle != INVALID_FILE_HANDLE)
        {
            // set system internal input output buffer size
            SetupComm(m_handle, m_readBufferSize <= 4096 ? 4096 : m_readBufferSize, m_readBufferSize <= 4096 ? 4096 : m_readBufferSize); // windows default 4096

            // get default parameter
            GetCommConfig(m_handle, &comConfigure, &configSize);
            GetCommState(m_handle, &(comConfigure.dcb));

            // set parameter
            comConfigure.dcb.BaudRate = m_baudRate;
            comConfigure.dcb.ByteSize = m_dataBits; // Number of bits/byte, 4-8
            comConfigure.dcb.Parity = m_parity;     // 0-4=None,Odd,Even,Mark,Space
            switch (m_stopbits)                     // 0,1,2 = 1, 1.5, 2
            {
                default: // default 1 stop bit
                case itas109::/*StopBits::*/ StopOne:
                    comConfigure.dcb.StopBits = 0;
                    break;
                case itas109::/*StopBits::*/ StopOneAndHalf:
                    comConfigure.dcb.StopBits = 1;
                    break;
                case itas109::/*StopBits::*/ StopTwo:
                    comConfigure.dcb.StopBits = 2;
                    break;
            }
            switch (m_flowControl)
            {
                default:                                  // default no flow control
                case itas109::/*FlowControl::*/ FlowNone: // No flow control
                    comConfigure.dcb.fOutxCtsFlow = FALSE;
                    comConfigure.dcb.fRtsControl = RTS_CONTROL_DISABLE;
                    comConfigure.dcb.fInX = FALSE;
                    comConfigure.dcb.fOutX = FALSE;
                    break;
                case itas109::/*FlowControl::*/ FlowSoftware: // Software(XON / XOFF) flow control
                    comConfigure.dcb.fOutxCtsFlow = FALSE;
                    comConfigure.dcb.fRtsControl = RTS_CONTROL_DISABLE;
                    comConfigure.dcb.fInX = TRUE;
                    comConfigure.dcb.fOutX = TRUE;
                    break;
                case itas109::/*FlowControl::*/ FlowHardware: // Hardware(RTS / CTS) flow control
                    comConfigure.dcb.fOutxCtsFlow = TRUE;
                    comConfigure.dcb.fRtsControl = RTS_CONTROL_HANDSHAKE;
                    comConfigure.dcb.fInX = FALSE;
                    comConfigure.dcb.fOutX = FALSE;
                    break;
            }

            comConfigure.dcb.fBinary = true;
            comConfigure.dcb.fInX = false;
            comConfigure.dcb.fOutX = false;
            comConfigure.dcb.fAbortOnError = false;
            comConfigure.dcb.fNull = false;

            if (SetCommConfig(m_handle, &comConfigure, configSize))
            {
                // @todo
                // Discards all characters from the output or input buffer of a specified communications resource. It
                // can also terminate pending read or write operations on the resource.
                PurgeComm(m_handle, PURGE_TXABORT | PURGE_TXCLEAR | PURGE_RXCLEAR | PURGE_RXABORT);

                // init event driven approach
                if (m_operateMode == itas109::/*OperateMode::*/ AsynchronousOperate)
                {
                    COMMTIMEOUTS comTimeout;
                    comTimeout.ReadIntervalTimeout = MAXDWORD;
                    comTimeout.ReadTotalTimeoutMultiplier = 0;
                    comTimeout.ReadTotalTimeoutConstant = 0;
                    comTimeout.WriteTotalTimeoutMultiplier = 0;
                    comTimeout.WriteTotalTimeoutConstant = 0;
                    SetCommTimeouts(m_handle, &comTimeout);

                    if (nullptr == m_overlapMonitor.hEvent)
                    {
                        m_lastError = itas109::ErrorInner;
                    }
                    else if (SetCommMask(m_handle, EV_RXCHAR)) // only event EV_RXCHAR
                    {
                        m_isEnableReadThread = true;
                        bRet = startReadThread();

                        if (bRet)
                        {
                            m_lastError = itas109::/*SerialPortError::*/ ErrorOK;
                        }
                        else
                        {
                            m_isEnableReadThread = false;
                            m_lastError = itas109::/*SerialPortError::*/ ErrorInner;
                        }
                    }
                    else
                    {
                        // Failed to set Comm Mask
                        bRet = false;
                        m_lastError = itas109::/*SerialPortError::*/ ErrorInvalidParam;
                    }
                }
                else
                {
                    COMMTIMEOUTS comTimeout;
                    comTimeout.ReadIntervalTimeout = MAXDWORD;
                    comTimeout.ReadTotalTimeoutMultiplier = 0;
                    comTimeout.ReadTotalTimeoutConstant = 0;
                    comTimeout.WriteTotalTimeoutMultiplier = 100;
                    comTimeout.WriteTotalTimeoutConstant = 500;
                    SetCommTimeouts(m_handle, &comTimeout);

                    bRet = true;
                    m_lastError = itas109::/*SerialPortError::*/ ErrorOK;
                }
            }
            else
            {
                // set com configure error
                bRet = false;
                m_lastError = itas109::/*SerialPortError::*/ ErrorInvalidParam;
            }
        }
        else
        {
            // 串口打开失败，增加提示信息
            switch (GetLastError())
            {
                // 串口不存在
                case ERROR_FILE_NOT_FOUND:
                {
                    m_lastError = itas109::/*SerialPortError::*/ ErrorNotExist;

                    break;
                }
                    // 串口拒绝访问
                case ERROR_ACCESS_DENIED:
                {
                    m_lastError = itas109::/*SerialPortError::*/ ErrorAccessDenied;

                    break;
                }
                default:
                    m_lastError = itas109::/*SerialPortError::*/ ErrorOpenFailed;
                    break;
            }
        }
    }
    else
    {
        bRet = false;
        m_lastError = itas109::/*SerialPortError::*/ ErrorOpenFailed;
    }

    if (!bRet)
    {
        closePort();
    }

    LOG_INFO("open %s. code: %d, message: %s", m_portName, getLastError(), getLastErrorMsg());

    return bRet;
}

void CSerialPortWinBase::closePort()
{
    LOG_INFO("%s close...", m_portName);

    if (isOpen())
    {
        stopReadThread();

        if (m_waitCommEventPending)
        {
            // The reader may have exited from a timeout callback without collecting the result.
            DWORD bytesTransferred = 0;
            GetOverlappedResult(m_handle, &m_overlapMonitor, &bytesTransferred, TRUE);

            m_waitCommEventPending = false;
        }

        // Discards all characters from the output or input buffer of a specified communications resource. It can
        // also terminate pending read or write operations on the resource.
        PurgeComm(m_handle, PURGE_TXABORT | PURGE_TXCLEAR | PURGE_RXCLEAR | PURGE_RXABORT);

        CloseHandle(m_handle);
        m_handle = INVALID_FILE_HANDLE;

        if (nullptr != m_overlapMonitor.hEvent)
        {
            ResetEvent(m_overlapMonitor.hEvent);
        }

        if (nullptr != m_overlapRead.hEvent)
        {
            ResetEvent(m_overlapRead.hEvent);
        }

        if (nullptr != m_overlapWrite.hEvent)
        {
            ResetEvent(m_overlapWrite.hEvent);
        }
    }

    LOG_INFO("%s close success", m_portName);
}

unsigned int CSerialPortWinBase::getReadBufferUsedLen()
{
    unsigned int usedLen = 0;

    if (isOpen())
    {
        if (m_operateMode == itas109::/*OperateMode::*/ AsynchronousOperate)
        {
            usedLen = p_readBuffer->getUsedLen();
        }
        else
        {
            usedLen = getReadBufferUsedLenNative();
        }

#ifdef CSERIALPORT_DEBUG
        if (usedLen > 0)
        {
            LOG_INFO("getReadBufferUsedLen: %u", usedLen);
        }
#endif
    }

    return usedLen;
}

int CSerialPortWinBase::readData(void *data, int size)
{
    itas109::IScopedLock lock(m_mutexRead);

    if (size <= 0)
    {
        return 0;
    }

    DWORD numBytes = 0;

    if (isOpen())
    {
        if (m_operateMode == itas109::/*OperateMode::*/ AsynchronousOperate)
        {
            numBytes = p_readBuffer->read((char *)data, size);
        }
        else
        {
            if (ReadFile(m_handle, data, (DWORD)size, &numBytes, nullptr))
            {
            }
            else
            {
                m_lastError = itas109::/*SerialPortError::*/ ErrorReadFailed;
                numBytes = (DWORD)-1;
            }
        }
    }
    else
    {
        m_lastError = itas109::/*SerialPortError::*/ ErrorNotOpen;
        numBytes = (DWORD)-1;
    }

#ifdef CSERIALPORT_DEBUG
    char hexStr[201]; // 100*2 + 1
    LOG_INFO("read. len: %d, hex(top100): %s", numBytes, itas109::IUtils::charToHexStr(hexStr, (const char *)data, numBytes > 100 ? 100 : numBytes));
#endif

    return numBytes;
}

int CSerialPortWinBase::writeData(const void *data, int size)
{
    itas109::IScopedLock lock(m_mutexWrite);

    DWORD numBytes = 0;

    if (isOpen())
    {
        // @todo maybe mutile thread not need this
        // Discards all characters from the output or input buffer of a specified communications resource. It can also
        // terminate pending read or write operations on the resource.
        //::PurgeComm(m_handle, PURGE_TXABORT | PURGE_TXCLEAR | PURGE_RXCLEAR | PURGE_RXABORT);

#ifdef CSERIALPORT_DEBUG
        char hexStr[201]; // 100*2 + 1
        LOG_INFO("%s write. len: %d, hex(top100): %s", m_portName, size, itas109::IUtils::charToHexStr(hexStr, (const char *)data, size > 100 ? 100 : size));
#endif

        if (m_operateMode == itas109::/*OperateMode::*/ AsynchronousOperate)
        {
            if (nullptr != m_overlapWrite.hEvent)
            {
                m_overlapWrite.Internal = 0;
                m_overlapWrite.InternalHigh = 0;
                m_overlapWrite.Offset = 0;
                m_overlapWrite.OffsetHigh = 0;
                ResetEvent(m_overlapWrite.hEvent);
            }
            else
            {
                m_lastError = itas109::/*SerialPortError::*/ ErrorWriteFailed;
                numBytes = (DWORD)-1;
            }

            if (!WriteFile(m_handle, (void *)data, (DWORD)size, &numBytes, &m_overlapWrite))
            {
                if (ERROR_IO_PENDING == GetLastError())
                {
                    GetOverlappedResult(m_handle, &m_overlapWrite, &numBytes, true);
                }
                else
                {
                    m_lastError = itas109::/*SerialPortError::*/ ErrorWriteFailed;
                    numBytes = (DWORD)-1;
                }
            }
        }
        else
        {
            if (WriteFile(m_handle, (void *)data, (DWORD)size, &numBytes, nullptr))
            {
            }
            else
            {
                m_lastError = itas109::/*SerialPortError::*/ ErrorWriteFailed;
                numBytes = (DWORD)-1;
            }
        }
    }
    else
    {
        m_lastError = itas109::/*SerialPortError::*/ ErrorNotOpen;
        numBytes = (DWORD)-1;
    }

    return numBytes;
}

bool CSerialPortWinBase::flushBuffers()
{
    itas109::IScopedLock lock(m_mutex);

    if (isOpen())
    {
        return TRUE == FlushFileBuffers(m_handle);
    }
    else
    {
        return false;
    }
}

bool CSerialPortWinBase::flushReadBuffers()
{
    itas109::IScopedLock lock(m_mutex);

    if (isOpen())
    {
        return TRUE == PurgeComm(m_handle, PURGE_RXCLEAR);
    }
    else
    {
        return false;
    }
}

bool CSerialPortWinBase::flushWriteBuffers()
{
    itas109::IScopedLock lock(m_mutex);

    if (isOpen())
    {
        return TRUE == PurgeComm(m_handle, PURGE_TXCLEAR);
    }
    else
    {
        return false;
    }
}

void CSerialPortWinBase::setDtr(bool set /*= true*/)
{
    itas109::IScopedLock lock(m_mutex);
    if (isOpen())
    {
        EscapeCommFunction(m_handle, set ? SETDTR : CLRDTR);
    }
}

void CSerialPortWinBase::setRts(bool set /*= true*/)
{
    itas109::IScopedLock lock(m_mutex);
    if (isOpen())
    {
        EscapeCommFunction(m_handle, set ? SETRTS : CLRRTS);
    }
}

void CSerialPortWinBase::beforeStopReadThread()
{
    // 唤醒等待的线程，避免join()阻塞
    if (INVALID_FILE_HANDLE != m_handle)
    {
#if _WIN32_WINNT >= 0x0600
        if (!SetCommMask(m_handle, 0)) // stop WaitCommEvent
        {
            CancelIoEx(m_handle, &m_overlapMonitor); // windows vista and above
        }
#else
        SetCommMask(m_handle, 0); // stop WaitCommEvent
#endif
        // SetEvent(m_overlapMonitor.hEvent); // stop WaitForSingleObject
    }
}

int CSerialPortWinBase::readDataNative(void *data, int size)
{
    itas109::IScopedLock lock(m_mutexRead);

    DWORD numBytes = 0;

    if (isOpen())
    {
        if (m_operateMode == itas109::/*OperateMode::*/ AsynchronousOperate)
        {
            if (nullptr != m_overlapRead.hEvent)
            {
                m_overlapRead.Internal = 0;
                m_overlapRead.InternalHigh = 0;
                m_overlapRead.Offset = 0;
                m_overlapRead.OffsetHigh = 0;
                ResetEvent(m_overlapRead.hEvent);
            }
            else
            {
                m_lastError = itas109::/*SerialPortError::*/ ErrorReadFailed;
                numBytes = (DWORD)-1;
            }

            if (!ReadFile(m_handle, (void *)data, (DWORD)size, &numBytes, &m_overlapRead))
            {
                if (ERROR_IO_PENDING == GetLastError())
                {
                    GetOverlappedResult(m_handle, &m_overlapRead, &numBytes, true);
                }
                else
                {
                    m_lastError = itas109::/*SerialPortError::*/ ErrorReadFailed;
                    numBytes = (DWORD)-1;
                }
            }
        }
        else
        {
            if (ReadFile(m_handle, (void *)data, (DWORD)size, &numBytes, nullptr))
            {
            }
            else
            {
                m_lastError = itas109::/*SerialPortError::*/ ErrorReadFailed;
                numBytes = (DWORD)-1;
            }
        }
    }
    else
    {
        m_lastError = itas109::/*SerialPortError::*/ ErrorNotOpen;
        numBytes = (DWORD)-1;
    }

    return numBytes;
}

unsigned int CSerialPortWinBase::getReadBufferUsedLenNative()
{
    DWORD dwError = 0;
    COMSTAT comstat;
    return ClearCommError(m_handle, &dwError, &comstat) ? (unsigned int)comstat.cbInQue : 0;
}

int CSerialPortWinBase::waitCommEventNative()
{
    const auto waitAfterError = [this]()
    {
        if (m_isEnableReadThread)
        {
            Sleep(10); // 10ms
        }
        return -1;
    };

    if (!m_waitCommEventPending) // first call WaitCommEvent
    {
        m_eventMask = 0;
        ResetEvent(m_overlapMonitor.hEvent);

        if (WaitCommEvent(m_handle, &m_eventMask, &m_overlapMonitor))
        {
            return (m_eventMask & EV_RXCHAR) ? 1 : waitAfterError();
        }

        if (ERROR_IO_PENDING != GetLastError())
        {
            return waitAfterError(); // failed
        }

        m_waitCommEventPending = true; // overlap pending
    }

    DWORD waitState = WaitForSingleObject(m_overlapMonitor.hEvent, 0 == m_readIntervalTimeoutMS ? INFINITE : m_readIntervalTimeoutMS);
    if (WAIT_TIMEOUT == waitState)
    {
        return 0; // timeout, keep pending
    }
    else if (WAIT_OBJECT_0 == waitState)
    {
        DWORD bytesTransferred = 0;
        if (GetOverlappedResult(m_handle, &m_overlapMonitor, &bytesTransferred, FALSE)) // get overlap result
        {
            m_waitCommEventPending = false; // overlap finished
            return (m_eventMask & EV_RXCHAR) ? 1 : waitAfterError();
        }
        else
        {
            m_waitCommEventPending = ERROR_IO_INCOMPLETE == GetLastError();
            return waitAfterError(); // failed
        }
    }

    return waitAfterError(); // failed
}