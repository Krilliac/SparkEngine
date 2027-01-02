#include <cstdint>
#include "ConsoleApp.h"
#include "CommandParser.h"
#include "ConsoleText.h"
#include "ConsoleHistoryPolicy.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>
#include <type_traits>
#ifdef SPARK_PLATFORM_WINDOWS
#include <conio.h>

namespace
{
    bool IsConnectedPipe(HANDLE handle)
    {
        if (handle == nullptr || handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_PIPE)
        {
            return false;
        }

        DWORD bytesAvailable = 0;
        return PeekNamedPipe(handle, nullptr, 0, nullptr, &bytesAvailable, nullptr) != FALSE;
    }
} // namespace
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <sys/select.h>
#include <termios.h>
#include <sys/stat.h>
#endif // SPARK_PLATFORM_WINDOWS

// ---------------------------------------------------------------------------
// Linux terminal helpers
// ---------------------------------------------------------------------------
#ifndef SPARK_PLATFORM_WINDOWS
// ANSI color codes for Linux terminal
static constexpr const char* ANSI_RESET = "\033[0m";
static constexpr const char* ANSI_GREEN_BOLD = "\033[1;32m";
static constexpr const char* ANSI_RED_BOLD = "\033[1;31m";
static constexpr const char* ANSI_YELLOW = "\033[33m";
static constexpr const char* ANSI_CYAN = "\033[36m";
static constexpr const char* ANSI_GRAY = "\033[90m";

// In engine-pipe mode stdin is the engine's log pipe, not the keyboard, so the
// keyboard helpers take the terminal descriptor explicitly (see PipeKeyboardThreadFunc).
static bool LinuxKbhit(int fd)
{
    if (fd < 0 || fd >= FD_SETSIZE)
    {
        return false;
    }
    struct timeval tv = {0, 0};
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fd, &fds);
    return select(fd + 1, &fds, nullptr, nullptr, &tv) > 0;
}

static char LinuxGetch(int fd)
{
    char ch = 0;
    struct termios oldt, newt;
    const bool isTerminal = tcgetattr(fd, &oldt) == 0;
    if (isTerminal)
    {
        newt = oldt;
        newt.c_lflag &= ~(ICANON | ECHO);
        tcsetattr(fd, TCSANOW, &newt);
    }
    if (read(fd, &ch, 1) < 0)
    {
        ch = 0;
    }
    if (isTerminal)
    {
        tcsetattr(fd, TCSANOW, &oldt);
    }
    return ch;
}

static bool LinuxIsStdinPipe()
{
    struct stat st;
    if (fstat(STDIN_FILENO, &st) == 0)
    {
        return S_ISFIFO(st.st_mode) || S_ISREG(st.st_mode);
    }
    return false;
}
#endif // !SPARK_PLATFORM_WINDOWS

// ---------------------------------------------------------------------------
// Console version — single-sourced. The narrow and wide forms must stay in
// sync; they exist only because the banner is written wide (WriteConsoleW to
// the display handle) while command results are narrow std::string.
// ---------------------------------------------------------------------------
namespace
{
    constexpr const char* kConsoleVersion = SPARK_CONSOLE_VERSION;
    constexpr const wchar_t* kConsoleVersionW = SPARK_CONSOLE_VERSION_W;

    std::string WideToUtf8(const std::wstring& value);
    std::wstring Utf8ToWide(const std::string& utf8);

    // Pure display-boundary sanitizer. It owns its result and consumes complete
    // terminal control sequences so their payload cannot alter the terminal.
    template <typename Char> std::basic_string<Char> ScrubDisplayText(const std::basic_string<Char>& input)
    {
        if constexpr (std::is_same_v<Char, char>)
        {
            return WideToUtf8(ScrubDisplayText(Utf8ToWide(input)));
        }
        else
        {
            enum class State : std::uint8_t
            {
                Text,
                Escape,
                Csi,
                ControlString,
                StringEscape
            };
            State state = State::Text;
            std::basic_string<Char> safe;
            safe.reserve(input.size());
            for (Char ch : input)
            {
                const auto code = static_cast<uint32_t>(static_cast<std::make_unsigned_t<decltype(ch)>>(ch));
                if (state == State::ControlString || state == State::StringEscape)
                {
                    if (code == 7 || code == 0x9C || (state == State::StringEscape && ch == '\\'))
                    {
                        state = State::Text;
                    }
                    else
                    {
                        state = code == 0x1B ? State::StringEscape : State::ControlString;
                    }
                    continue;
                }
                if (state == State::Csi)
                {
                    if (code >= 0x40 && code <= 0x7E)
                    {
                        state = State::Text;
                    }
                    continue;
                }
                if (state == State::Escape)
                {
                    state = ch == '['                                                         ? State::Csi
                            : (ch == ']' || ch == 'P' || ch == 'X' || ch == '^' || ch == '_') ? State::ControlString
                                                                                              : State::Text;
                    continue;
                }
                if (code == 0x1B)
                {
                    state = State::Escape;
                }
                else if (code == 0x9B)
                {
                    state = State::Csi;
                }
                else if (code == 0x90 || code == 0x98 || code == 0x9D || code == 0x9E || code == 0x9F)
                {
                    state = State::ControlString;
                }
                else if ((code >= 0x20 && (code < 0x7F || code > 0x9F)) || ch == '\n' || ch == '\t')
                {
                    safe.push_back(ch);
                }
            }
            return safe;
        }
    }

    std::string WideToUtf8(const std::wstring& value)
    {
#ifdef SPARK_PLATFORM_WINDOWS
        if (value.empty())
            return {};
        const int length =
            WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        if (length <= 0)
            return {};
        std::string output(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), output.data(), length, nullptr,
                            nullptr);
        return output;
#else
        std::string output;
        for (wchar_t character : value)
        {
            const auto cp = static_cast<uint32_t>(static_cast<std::make_unsigned_t<decltype(character)>>(character));
            if (cp <= 0x7F)
            {
                output.push_back(static_cast<char>(cp));
            }
            else if (cp <= 0x7FF)
            {
                output.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                output.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp <= 0xFFFF)
            {
                output.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                output.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                output.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp <= 0x10FFFF)
            {
                output.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                output.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                output.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                output.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }
        return output;
#endif
    }

    void LocalTimeSafe(std::time_t timeVal, std::tm& outTm) noexcept
    {
#ifdef SPARK_PLATFORM_WINDOWS
        localtime_s(&outTm, &timeVal);
#else
        localtime_r(&timeVal, &outTm);
#endif
    }

    std::wstring Utf8ToWide(const std::string& utf8)
    {
        if (utf8.empty())
        {
            return {};
        }
#ifdef SPARK_PLATFORM_WINDOWS
        const int wideLen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (wideLen > 0)
        {
            std::wstring wide(static_cast<size_t>(wideLen), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), wideLen);
            return wide;
        }
#endif
        std::wstring wide;
        for (size_t offset = 0; offset < utf8.size();)
        {
            const auto lead = static_cast<unsigned char>(utf8[offset++]);
            uint32_t code = lead;
            size_t continuation = 0;
            if (lead >= 0xC2 && lead <= 0xDF)
            {
                code = lead & 0x1F;
                continuation = 1;
            }
            else if (lead >= 0xE0 && lead <= 0xEF)
            {
                code = lead & 0x0F;
                continuation = 2;
            }
            else if (lead >= 0xF0 && lead <= 0xF4)
            {
                code = lead & 0x07;
                continuation = 3;
            }
            else if (lead >= 0x80)
            {
                wide.push_back(L'\uFFFD');
                continue;
            }
            const uint32_t minimum = continuation == 1   ? 0x80
                                     : continuation == 2 ? 0x800
                                     : continuation == 3 ? 0x10000
                                                         : 0;
            bool valid = continuation <= utf8.size() - offset;
            for (size_t i = 0; valid && i < continuation; ++i)
            {
                const auto byte = static_cast<unsigned char>(utf8[offset + i]);
                valid = (byte & 0xC0) == 0x80;
                code = (code << 6) | (byte & 0x3F);
            }
            if (!valid || code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            {
                wide.push_back(L'\uFFFD');
                continue;
            }
            offset += continuation;
            if constexpr (sizeof(wchar_t) == 2)
            {
                if (code > 0xFFFF)
                {
                    code -= 0x10000;
                    wide.push_back(static_cast<wchar_t>(0xD800 + (code >> 10)));
                    wide.push_back(static_cast<wchar_t>(0xDC00 + (code & 0x3FF)));
                    continue;
                }
            }
            wide.push_back(static_cast<wchar_t>(code));
        }
        return wide;
    }

    std::string FoldAscii(std::string text)
    {
        for (char& ch : text)
        {
            if (ch >= 'A' && ch <= 'Z')
            {
                ch = static_cast<char>(ch + ('a' - 'A'));
            }
        }
        return text;
    }
} // namespace

#ifdef SPARK_PLATFORM_WINDOWS
HANDLE ConsoleApp::DisplayHandle()
{
    static HANDLE displayHandle = []() -> HANDLE
    {
        // The engine launches us with CaptureStdout() and no CREATE_NEW_CONSOLE,
        // and it is a wWinMain process, so we inherit a pipe for stdout and no
        // console at all. Make our own window, then talk to it directly.
        if (GetConsoleWindow() == nullptr)
        {
            AllocConsole();
        }

        HANDLE screenBuffer = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        return screenBuffer != INVALID_HANDLE_VALUE ? screenBuffer : GetStdHandle(STD_OUTPUT_HANDLE);
    }();
    return displayHandle;
}

void ConsoleApp::WriteDisplay(const std::wstring& text)
{
    DWORD written = 0;
    WriteConsoleW(DisplayHandle(), text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr);
}

void ConsoleApp::ClearDisplay()
{
    const HANDLE display = DisplayHandle();
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(display, &info))
        return;

    const DWORD cellCount = static_cast<DWORD>(info.dwSize.X) * static_cast<DWORD>(info.dwSize.Y);
    const COORD origin{0, 0};
    DWORD written = 0;
    FillConsoleOutputCharacterW(display, L' ', cellCount, origin, &written);
    FillConsoleOutputAttribute(display, info.wAttributes, cellCount, origin, &written);
    SetConsoleCursorPosition(display, origin);
}
#endif // SPARK_PLATFORM_WINDOWS

ConsoleApp::ConsoleApp(bool enginePipeRequested, bool batchMode)
    : m_running(true), m_enginePipeRequested(enginePipeRequested), m_batchMode(batchMode),
#ifdef SPARK_PLATFORM_WINDOWS
      m_consoleOutput(batchMode ? GetStdHandle(STD_OUTPUT_HANDLE) : DisplayHandle()),
      m_consoleInput(GetStdHandle(STD_INPUT_HANDLE))
#else
      m_consoleOutput(STDOUT_FILENO), m_consoleInput(STDIN_FILENO)
#endif
{
    RegisterDefaultCommands();

    if (m_enginePipeRequested)
    {
        // Start engine input reading thread (joined in destructor).
        m_engineInputThread = std::thread(&ConsoleApp::ReadEngineInput, this);
    }

    if (!m_batchMode)
    {
        PrintLog(L"Console initialized with engine communication support.");
    }
}

ConsoleApp::~ConsoleApp()
{
    m_running = false;
    if (m_engineInputThread.joinable())
    {
        m_engineInputThread.join();
    }
}

void ConsoleApp::PrintBanner()
{
#ifdef SPARK_PLATFORM_WINDOWS
    // stdout is the engine's command channel (see the Linux note below); the
    // engine used to execute every one of these banner lines as a command.
    ClearDisplay();
    WriteDisplay(L"========================================\n");
    WriteDisplay(std::wstring(L"   Spark Engine Console v") + kConsoleVersionW + L"\n");
    WriteDisplay(L"   Type 'help' for commands, 'history' to recall\n");
    WriteDisplay(L"========================================\n\n");
#else
    // On Linux the subprocess's stdout is wired straight into the engine's
    // ConsoleProcessManager command queue. Writing the banner to stdout would
    // make the engine interpret each banner line as a console command and
    // emit "Unknown command: ..." back to the user. Route human-facing text
    // through stderr so stdout is reserved for commands only.
    std::cerr << "========================================" << std::endl;
    std::cerr << "   Spark Engine Console v" << kConsoleVersion << std::endl;
    std::cerr << "   Type 'help' for commands, 'history' to recall" << std::endl;
    std::cerr << "========================================" << std::endl;
    std::cerr << std::endl;
#endif
    PrintLog(L"Console application started. Type 'help' for commands or 'exit' to quit.");
}

bool ConsoleApp::DetectPipeMode()
{
#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
    bool pipeMode = m_enginePipeRequested && IsConnectedPipe(hStdin);
#else
    bool pipeMode = m_enginePipeRequested && LinuxIsStdinPipe();
#endif
    if (pipeMode)
    {
        PrintLog(L"Connected to Spark Engine via pipe communication.");
    }
    else
    {
        PrintLog(L"Running in standalone mode. Engine commands will not be available.");
        PrintLog(L"Waiting for SparkEngine to connect... (or type commands to use standalone)");
    }
    return pipeMode;
}

void ConsoleApp::PrintPipePrompt()
{
    std::lock_guard<std::mutex> lock(m_outputMutex);
#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hConsoleOut = DisplayHandle();

    SetConsoleTextAttribute(hConsoleOut, FOREGROUND_GREEN | FOREGROUND_INTENSITY);
    WriteConsoleW(hConsoleOut, L"> ", 2, NULL, NULL);
    SetConsoleTextAttribute(hConsoleOut, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
#else
    // stderr: a prompt on stdout would prefix the next forwarded command with "> ".
    std::cerr << ANSI_GREEN_BOLD << "> " << ANSI_RESET << std::flush;
#endif
}

void ConsoleApp::PollPipeModeInput(std::string& input, int& noInputCounter, bool& pipeMode,
                                   std::atomic<bool>& keyboardThreadRunning)
{
    // Just sleep and let the keyboard thread and ReadEngineInput thread do their work
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    noInputCounter++;
    if (noInputCounter > 100)
    { // Check connection every 10 seconds
#ifdef SPARK_PLATFORM_WINDOWS
        HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
        if (!IsConnectedPipe(hStdin))
        {
            PrintLog(L"Engine connection lost. Switching to standalone mode.");
            pipeMode = false;
            keyboardThreadRunning = false;
        }
#endif
        noInputCounter = 0;
    }
}

namespace
{
    // Drain the entire offending record so its suffix cannot become a command.
    bool ReadCommandLine(std::istream& stream, std::string& line)
    {
        line.clear();
        char ch;
        bool oversized = false;
        while (stream.get(ch) && ch != '\n')
        {
            if (line.size() < ConsoleText::MaxLineBytes + 1)
            {
                line.push_back(ch);
            }
            else
            {
                oversized = true;
            }
        }
        if (!stream && line.empty())
        {
            return false;
        }
        if (stream && !line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (oversized || !ConsoleText::ValidLine(line))
        {
            line.clear();
        }
        return true;
    }
} // namespace

void ConsoleApp::PollStandaloneInput(std::string& input)
{
#ifdef SPARK_PLATFORM_WINDOWS
    SetConsoleColor(FOREGROUND_GREEN | FOREGROUND_INTENSITY);
#else
    std::cout << ANSI_GREEN_BOLD;
#endif
    std::cout << "> ";
#ifdef SPARK_PLATFORM_WINDOWS
    SetConsoleColor(FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
#else
    std::cout << ANSI_RESET;
#endif
    std::cout.flush();

    if (ReadCommandLine(std::cin, input))
    {
        const size_t first = input.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
        {
            input.clear();
            return;
        }
        const size_t last = input.find_last_not_of(" \t\r\n");
        input = input.substr(first, last - first + 1);
        if (!input.empty())
        {
            std::string resolved = ResolveAlias(input);
            AddToHistory(input, resolved);
            if (resolved == "exit" || resolved == "quit")
            {
                PrintLog(L"Console shutting down...");
                m_running = false;
                return;
            }
            ExecuteCommand(resolved);
        }
    }
    else
    {
        PrintLog(L"Input stream closed. Exiting...");
        m_running = false;
    }
}

void ConsoleApp::PipeKeyboardThreadFunc(std::string& input, std::atomic<bool>& keyboardThreadRunning)
{
#ifndef SPARK_PLATFORM_WINDOWS
    // stdin carries the engine's log stream in pipe mode; reading keys from it
    // would steal log bytes and forward whole log lines back to the engine as
    // commands. Read the controlling terminal instead, and accept no keyboard
    // input when there is none (headless, CI, or a detached engine).
    const int keyboardFd = open("/dev/tty", O_RDONLY | O_NOCTTY | O_CLOEXEC);
    if (keyboardFd < 0)
    {
        PrintLog(L"No controlling terminal: keyboard input is disabled in engine-pipe mode.");
        return;
    }
#endif
    int historyCursor = -1;
    std::string savedDraft;
#ifdef SPARK_PLATFORM_WINDOWS
    wchar_t pendingHighSurrogate = 0;
#endif

    while (keyboardThreadRunning && m_running)
    {
#ifdef SPARK_PLATFORM_WINDOWS
        if (_kbhit())
        {
            int rawKey = _getwch();
            // Consume 2-byte Win32 console extended scan codes (0 or 0xE0) so arrow/function/delete
            // keys navigate history rather than injecting literal 'H'/'P'/'K'/'M'/'S' characters.
            if (rawKey == 0 || rawKey == 0xE0)
            {
                int scanCode = _getwch();
                if (scanCode == 72) // Up arrow
                {
                    HandleHistoryNavigation(input, historyCursor, savedDraft, -1);
                }
                else if (scanCode == 80) // Down arrow
                {
                    HandleHistoryNavigation(input, historyCursor, savedDraft, 1);
                }
                continue;
            }
            if (rawKey >= 0xD800 && rawKey <= 0xDBFF)
            {
                pendingHighSurrogate = static_cast<wchar_t>(rawKey);
                continue;
            }
            if (rawKey >= 0xDC00 && rawKey <= 0xDFFF)
            {
                if (pendingHighSurrogate == 0)
                    continue;
                const std::wstring pair{pendingHighSurrogate, static_cast<wchar_t>(rawKey)};
                pendingHighSurrogate = 0;
                input += WideToUtf8(pair);
                std::lock_guard<std::mutex> outputLock(m_outputMutex);
                WriteConsoleW(DisplayHandle(), pair.data(), static_cast<DWORD>(pair.size()), nullptr, nullptr);
                continue;
            }
            pendingHighSurrogate = 0;
            if (rawKey >= 0xA0 && rawKey <= 0xFFFF)
            {
                const std::wstring wide(1, static_cast<wchar_t>(rawKey));
                input += WideToUtf8(wide);
                std::lock_guard<std::mutex> outputLock(m_outputMutex);
                WriteConsoleW(DisplayHandle(), wide.data(), 1, nullptr, nullptr);
                continue;
            }
            if (rawKey > 127)
                continue;
            char ch = static_cast<char>(rawKey);
#else
        if (LinuxKbhit(keyboardFd))
        {
            char ch = LinuxGetch(keyboardFd);
            if (ch == 27) // ANSI CSI escape sequence (e.g. ESC [ A / ESC [ B)
            {
                if (LinuxKbhit(keyboardFd))
                {
                    char bracket = LinuxGetch(keyboardFd);
                    if (bracket == '[' && LinuxKbhit(keyboardFd))
                    {
                        char code = LinuxGetch(keyboardFd);
                        if (code == 'A')
                        {
                            HandleHistoryNavigation(input, historyCursor, savedDraft, -1);
                        }
                        else if (code == 'B')
                        {
                            HandleHistoryNavigation(input, historyCursor, savedDraft, 1);
                        }
                        else if (code >= '0' && code <= '9' && LinuxKbhit(keyboardFd))
                        {
                            (void)LinuxGetch(keyboardFd); // trailing '~'
                        }
                    }
                }
                continue;
            }
#endif
            if (ch == '\r' || ch == '\n')
            {
                historyCursor = -1;
                savedDraft.clear();
                if (!input.empty())
                {
                    std::string resolved = ResolveAlias(input);
                    std::string command;
                    CommandArgs args;
                    const bool valid = CommandParser::ParseCommandLine(resolved, command, args);
                    if (valid)
                    {
                        AddToHistory(input, resolved);
                    }
                    if (resolved == "exit" || resolved == "quit")
                    {
                        PrintLog(L"Console shutting down...");
                        m_running = false;
                        keyboardThreadRunning = false;
                        break;
                    }
                    if (!valid)
                    {
                        PrintLog(L"Invalid command line.");
                    }
                    else if (m_commandRegistry.HasCommand(command))
                    {
                        ExecuteCommand(resolved);
                    }
                    else
                    {
                        std::lock_guard<std::mutex> outputLock(m_outputMutex);
                        std::cout << resolved << '\n';
                        std::cout.flush();
                    }
                    input.clear();
                }
#ifdef SPARK_PLATFORM_WINDOWS
                HANDLE hConsoleOut = DisplayHandle();
                {
                    std::lock_guard<std::mutex> outputLock(m_outputMutex);
                    WriteConsoleW(hConsoleOut, L"\n", 1, NULL, NULL);
                }
#else
                {
                    std::lock_guard<std::mutex> outputLock(m_outputMutex);
                    std::cerr << std::endl;
                }
#endif
                PrintPipePrompt();
            }
            else if (ch == '\b' || ch == 127)
            {
                historyCursor = -1;
                HandleBackspaceKey(input);
            }
            else if (ch == '\t')
            {
                HandleTabCompletion(input);
            }
#ifdef SPARK_PLATFORM_WINDOWS
            else if (ch == 27)
            {
                historyCursor = -1;
                savedDraft.clear();
                ReplaceInputLine(input, "");
            }
#endif
            else if ((ch >= 32 && ch <= 126)
#ifndef SPARK_PLATFORM_WINDOWS
                     || static_cast<unsigned char>(ch) >= 0x80
#endif
            )
            {
                historyCursor = -1;
                HandlePrintableChar(input, ch);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
#ifndef SPARK_PLATFORM_WINDOWS
    close(keyboardFd);
#endif
}

void ConsoleApp::Run()
{
    PrintBanner();
    bool pipeMode = DetectPipeMode();

    std::string input;
    int noInputCounter = 0;

    std::thread keyboardThread;
    std::atomic<bool> keyboardThreadRunning{false};

    if (pipeMode)
    {
        PrintPipePrompt();
        keyboardThreadRunning = true;
        keyboardThread =
            std::thread(&ConsoleApp::PipeKeyboardThreadFunc, this, std::ref(input), std::ref(keyboardThreadRunning));
    }

    while (m_running)
    {
        if (pipeMode)
        {
            PollPipeModeInput(input, noInputCounter, pipeMode, keyboardThreadRunning);
            if (!pipeMode && keyboardThread.joinable())
            {
                // Join before switching to PollStandaloneInput so both threads never touch `input` concurrently.
                keyboardThreadRunning = false;
                keyboardThread.join();
                input.clear();
            }
        }
        else
        {
            PollStandaloneInput(input);
        }
    }

    // Cleanup keyboard thread
    if (keyboardThreadRunning)
    {
        keyboardThreadRunning = false;
    }
    if (keyboardThread.joinable())
    {
        keyboardThread.join();
    }

    PrintLog(L"Console application terminated.");
}

void ConsoleApp::RunBatch(std::istream& input)
{
    std::string line;
    while (m_running && ReadCommandLine(input, line))
    {
        line.erase(0, line.find_first_not_of(" \t\r\n"));
        const size_t end = line.find_last_not_of(" \t\r\n");
        if (end == std::string::npos)
        {
            continue;
        }
        line.resize(end + 1);
        if (line == "exit" || line == "quit")
        {
            m_running = false;
            break;
        }
        ExecuteCommand(line);
    }
}

void ConsoleApp::ProcessPipeMessages(const std::string& message)
{
    for (const std::string& pipeLine : m_pipeMessageFramer.Push(message))
    {
#ifdef SPARK_PLATFORM_WINDOWS
        OutputDebugStringA(("ReadEngineInput: Processing line: " + pipeLine + "\n").c_str());
#endif

        std::wstring wMessage = ScrubDisplayText(Utf8ToWide(pipeLine));
        PrintEngineLog(wMessage);

        // PrintEngineLog above takes m_outputMutex and releases it before returning,
        // so a fresh guard is required here: the buffer is also mutated by PrintLog
        // and read by the 'status'/'diag' command handlers on other threads.
        std::lock_guard<std::mutex> lock(m_outputMutex);
        m_messageBuffer.push_back(wMessage);
        if (m_messageBuffer.size() > MAX_BUFFER_SIZE)
        {
            m_messageBuffer.pop_front();
        }
    }
}

#ifdef SPARK_PLATFORM_WINDOWS
bool ConsoleApp::PollWindowsPipeData(HANDLE hStdin)
{
    char buffer[1024];
    DWORD bytesRead = 0;
    DWORD bytesAvailable = 0;
    BOOL pipeResult = PeekNamedPipe(hStdin, NULL, 0, NULL, &bytesAvailable, NULL);

    if (!pipeResult)
    {
        DWORD error = GetLastError();
        if (error == ERROR_BROKEN_PIPE || error == ERROR_NO_DATA || error == ERROR_INVALID_HANDLE)
        {
            PrintLog(L"Engine pipe connection lost.");
            OutputDebugStringA("ReadEngineInput: Pipe connection lost\n");
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return true;
    }

    if (bytesAvailable > 0)
    {
        OutputDebugStringA(("ReadEngineInput: " + std::to_string(bytesAvailable) + " bytes available\n").c_str());

        DWORD bytesToRead = std::min(bytesAvailable, static_cast<DWORD>(sizeof(buffer) - 1));
        if (ReadFile(hStdin, buffer, bytesToRead, &bytesRead, NULL))
        {
            if (bytesRead > 0)
            {
                std::string message(buffer, static_cast<size_t>(bytesRead));

                ProcessPipeMessages(message);
            }
        }
        else
        {
            DWORD error = GetLastError();
            OutputDebugStringA(("ReadEngineInput: ReadFile failed with error " + std::to_string(error) + "\n").c_str());
            if (error == ERROR_BROKEN_PIPE || error == ERROR_NO_DATA)
            {
                PrintLog(L"Engine connection lost.");
                return false;
            }
        }
    }

    return true;
}

void ConsoleApp::ReadEngineInputWindows()
{
    HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);

    OutputDebugStringA("ReadEngineInput: Starting engine input reader thread\n");

    if (IsConnectedPipe(hStdin))
    {
        PrintLog(L"Connected to engine via pipe communication.");
        OutputDebugStringA("ReadEngineInput: Pipe connection confirmed\n");
    }
    else
    {
        PrintLog(L"No pipe connection detected. Running in standalone mode.");
        OutputDebugStringA("ReadEngineInput: No pipe connection detected\n");
        return;
    }

    while (m_running)
    {
        if (!PollWindowsPipeData(hStdin))
        {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    OutputDebugStringA("ReadEngineInput: Engine input reader thread terminated\n");
    OnEnginePipeClosed();
}
#else
void ConsoleApp::ReadEngineInputPosix()
{
    if (!LinuxIsStdinPipe())
    {
        PrintLog(L"No pipe connection detected. Running in standalone mode.");
        return;
    }

    PrintLog(L"Connected to engine via pipe communication.");

    while (m_running)
    {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);

        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 50000; // 50ms timeout

        int ret = select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv);
        if (ret > 0 && FD_ISSET(STDIN_FILENO, &fds))
        {
            char buffer[1024];
            ssize_t bytesRead = read(STDIN_FILENO, buffer, sizeof(buffer) - 1);
            if (bytesRead > 0)
            {
                ProcessPipeMessages(std::string(buffer, static_cast<size_t>(bytesRead)));
            }
            else if (bytesRead == 0)
            {
                PrintLog(L"Engine pipe connection closed.");
                break;
            }
            else if (errno != EINTR && errno != EAGAIN)
            {
                PrintLog(L"Engine pipe read error.");
                break;
            }
        }
        else if (ret < 0 && errno != EINTR)
        {
            PrintLog(L"Engine pipe read error.");
            break;
        }
    }

    OnEnginePipeClosed();
}
#endif // SPARK_PLATFORM_WINDOWS

void ConsoleApp::OnEnginePipeClosed()
{
    PrintLog(L"Engine input reader thread terminated.");
    if (!m_running)
    {
        return;
    }

    // The engine closed (or lost) its end of the pipe: it shut down or died.
    // A pipe child has no reason to outlive it. Ending here lets the engine's
    // Shutdown() see a graceful exit instead of killing us after its grace
    // period, and stops an orphan from idling forever after an engine crash —
    // headless there is no terminal to type "exit" into. Run() and the keyboard
    // thread both poll m_running.
    PrintLog(L"Engine disconnected. Console exiting.");
    m_running = false;
}

void ConsoleApp::ReadEngineInput()
{
#ifdef SPARK_PLATFORM_WINDOWS
    ReadEngineInputWindows();
#else
    ReadEngineInputPosix();
#endif
}

void ConsoleApp::HandleBackspaceKey(std::string& input)
{
    if (!input.empty())
    {
        const auto last = static_cast<unsigned char>(input.back());
        input.pop_back();
        if ((last & 0xC0) == 0x80)
        {
            while (!input.empty() && (static_cast<unsigned char>(input.back()) & 0xC0) == 0x80)
            {
                input.pop_back();
            }
            if (!input.empty())
            {
                input.pop_back();
            }
        }
        std::lock_guard<std::mutex> outputLock(m_outputMutex);
#ifdef SPARK_PLATFORM_WINDOWS
        HANDLE hOut = DisplayHandle();
        WriteConsoleW(hOut, L"\b \b", 3, NULL, NULL);
#else
        std::cerr << "\b \b" << std::flush; // Display only: stdout carries commands.
#endif
    }
}

void ConsoleApp::HandlePrintableChar(std::string& input, char ch)
{
    input += ch;
    std::lock_guard<std::mutex> outputLock(m_outputMutex);
#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hOut = DisplayHandle();
    wchar_t wch = static_cast<wchar_t>(ch);
    WriteConsoleW(hOut, &wch, 1, NULL, NULL);
#else
    std::cerr << ch << std::flush; // Display only: stdout carries commands.
#endif
}

void ConsoleApp::ReplaceInputLine(std::string& input, const std::string& replacement)
{
    std::lock_guard<std::mutex> lock(m_outputMutex);
    const size_t oldLen = input.size();
#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hOut = DisplayHandle();
    for (size_t i = 0; i < oldLen; ++i)
    {
        WriteConsoleW(hOut, L"\b \b", 3, NULL, NULL);
    }
    if (!replacement.empty())
    {
        std::wstring wide = Utf8ToWide(replacement);
        WriteConsoleW(hOut, wide.c_str(), static_cast<DWORD>(wide.size()), NULL, NULL);
    }
#else
    for (size_t i = 0; i < oldLen; ++i)
    {
        std::cerr << "\b \b";
    }
    std::cerr << replacement << std::flush;
#endif
    input = replacement;
}

void ConsoleApp::HandleHistoryNavigation(std::string& input, int& historyCursor, std::string& savedDraft, int direction)
{
    std::string nextText;
    {
        std::lock_guard<std::mutex> lock(m_historyMutex);
        if (m_commandHistory.empty())
        {
            return;
        }
        const int historySize = static_cast<int>(m_commandHistory.size());
        if (direction < 0)
        {
            if (historyCursor < 0)
            {
                savedDraft = input;
                historyCursor = historySize - 1;
            }
            else if (historyCursor > 0)
            {
                --historyCursor;
            }
            nextText = m_commandHistory[static_cast<size_t>(historyCursor)];
        }
        else
        {
            if (historyCursor < 0)
            {
                return;
            }
            if (historyCursor + 1 < historySize)
            {
                ++historyCursor;
                nextText = m_commandHistory[static_cast<size_t>(historyCursor)];
            }
            else
            {
                historyCursor = -1;
                nextText = savedDraft;
            }
        }
    }
    ReplaceInputLine(input, nextText);
}

void ConsoleApp::HandleTabCompletion(std::string& input)
{
    // Only auto-complete the leading command token when no spaces have been typed yet
    const size_t firstNonSpace = input.find_first_not_of(" \t");
    if (firstNonSpace == std::string::npos || input.find(' ', firstNonSpace) != std::string::npos)
    {
        return;
    }

    const std::string prefix = input.substr(firstNonSpace);
    std::vector<std::string> candidates = m_commandRegistry.GetCompletions(prefix);
    {
        std::lock_guard<std::mutex> lock(m_aliasMutex);
        for (const auto& [aliasName, target] : m_aliases)
        {
            (void)target;
            if (aliasName.starts_with(prefix) &&
                std::find(candidates.begin(), candidates.end(), aliasName) == candidates.end())
            {
                candidates.push_back(aliasName);
            }
        }
    }
    static constexpr const char* kForwardedBuiltins[] = {"fps", "info", "memory_info", "test_assert", "crash_mode"};
    for (const char* engineCmd : kForwardedBuiltins)
    {
        std::string name(engineCmd);
        if (name.starts_with(prefix) && std::find(candidates.begin(), candidates.end(), name) == candidates.end())
        {
            candidates.push_back(std::move(name));
        }
    }

    if (candidates.empty())
    {
        return;
    }
    std::sort(candidates.begin(), candidates.end());

    if (candidates.size() == 1)
    {
        ReplaceInputLine(input, candidates[0] + " ");
        return;
    }

    // Complete longest shared prefix across all candidates
    std::string common = candidates[0];
    for (size_t i = 1; i < candidates.size(); ++i)
    {
        size_t matchLen = 0;
        while (matchLen < common.size() && matchLen < candidates[i].size() &&
               common[matchLen] == candidates[i][matchLen])
        {
            ++matchLen;
        }
        common.resize(matchLen);
    }
    if (common.size() > prefix.size())
    {
        ReplaceInputLine(input, common);
    }
}

std::string ConsoleApp::ResolveAlias(const std::string& input)
{
    std::istringstream iss(input);
    std::string firstWord;
    iss >> firstWord;

    std::lock_guard<std::mutex> lock(m_aliasMutex);
    auto it = m_aliases.find(firstWord);
    if (it != m_aliases.end())
    {
        std::string rest;
        std::getline(iss, rest);
        return it->second + rest;
    }
    return input;
}

void ConsoleApp::PrintLog(const std::wstring& msg)
{
    const std::wstring safeMsg = ScrubDisplayText(msg);
    std::lock_guard<std::mutex> lock(m_outputMutex);
    if (m_batchMode)
    {
        std::string narrow = WideToUtf8(safeMsg);
        std::cout << narrow << std::endl;
        return;
    }

    // Add thread-safe timestamp
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    std::tm localTm{};
    LocalTimeSafe(time_t, localTm);

#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hConsoleOut = DisplayHandle();

    // Format timestamp
    std::wstringstream timeStr;
    timeStr << std::put_time(&localTm, L"[%H:%M:%S] ");

    SetConsoleTextAttribute(hConsoleOut, FOREGROUND_BLUE | FOREGROUND_GREEN);
    DWORD written;
    std::wstring timestamp = timeStr.str();
    WriteConsoleW(hConsoleOut, timestamp.c_str(), static_cast<DWORD>(timestamp.length()), &written, NULL);

    SetConsoleTextAttribute(hConsoleOut, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
    WriteConsoleW(hConsoleOut, safeMsg.c_str(), static_cast<DWORD>(safeMsg.length()), &written, NULL);
    WriteConsoleW(hConsoleOut, L"\n", 1, &written, NULL);
#else
    std::stringstream timeStr;
    timeStr << std::put_time(&localTm, "[%H:%M:%S] ");

    std::string narrowMsg = WideToUtf8(safeMsg);
    // stderr, not stdout — stdout is the command channel to the engine.
    std::cerr << ANSI_CYAN << timeStr.str() << ANSI_RESET << narrowMsg << std::endl;
#endif

    // Manage buffer size
    m_messageBuffer.push_back(safeMsg);
    if (m_messageBuffer.size() > MAX_BUFFER_SIZE)
    {
        m_messageBuffer.pop_front();
    }
}

void ConsoleApp::PrintDuplicateSkipNotice(int skippedCount)
{
    auto currentTime = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(currentTime);
    std::tm localTm{};
    LocalTimeSafe(time_t, localTm);
#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hConsoleOut = DisplayHandle();
    SetConsoleTextAttribute(hConsoleOut, FOREGROUND_RED | FOREGROUND_GREEN);

    std::wstringstream skipMsg;
    skipMsg << L"[" << std::put_time(&localTm, L"%H:%M:%S") << L"] ENGINE: (Skipped " << skippedCount
            << L" duplicate messages)\n";

    std::wstring skipStr = skipMsg.str();
    DWORD written;
    WriteConsoleW(hConsoleOut, skipStr.c_str(), static_cast<DWORD>(skipStr.length()), &written, NULL);
#else
    std::stringstream skipMsg;
    skipMsg << "[" << std::put_time(&localTm, "%H:%M:%S") << "] ENGINE: (Skipped " << skippedCount
            << " duplicate messages)";
    std::cerr << ANSI_YELLOW << skipMsg.str() << ANSI_RESET << std::endl;
#endif
}

void ConsoleApp::PrintEngineLog(const std::wstring& msg)
{
    const std::wstring safeMsg = ScrubDisplayText(msg);
    std::lock_guard<std::mutex> lock(m_outputMutex);

    // Instance-scoped duplicate burst filtering
    auto now = std::chrono::steady_clock::now();
    auto timeDiff = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastEngineLogTime).count();

    if (!m_lastEngineMessage.empty() && safeMsg == m_lastEngineMessage && timeDiff < 200)
    {
        m_duplicateCount++;
        if (m_duplicateCount > 3)
        {
            return;
        }
    }
    else
    {
        if (m_duplicateCount > 3)
        {
            PrintDuplicateSkipNotice(m_duplicateCount - 3);
        }
        m_duplicateCount = 0;
        m_lastEngineMessage = safeMsg;
        m_lastEngineLogTime = now;
    }

    auto currentTime = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(currentTime);
    std::tm localTm{};
    LocalTimeSafe(time_t, localTm);

    const std::string lower = FoldAscii(WideToUtf8(safeMsg));
    if (!m_logFilter.empty() && lower.find(m_logFilter) == std::string::npos)
    {
        return;
    }
    const bool isError = lower.find("[error") != std::string::npos || lower.find("[fatal") != std::string::npos ||
                         lower.find("[crash") != std::string::npos;
    const bool isWarn = !isError && lower.find("[warn") != std::string::npos;
    const bool isSuccess = !isError && !isWarn && lower.find("[success") != std::string::npos;
    const bool isDebug = !isError && !isWarn && !isSuccess &&
                         (lower.find("[debug") != std::string::npos || lower.find("[trace") != std::string::npos);

#ifdef SPARK_PLATFORM_WINDOWS
    HANDLE hConsoleOut = DisplayHandle();

    std::wstringstream fullMsg;
    fullMsg << L"[" << std::put_time(&localTm, L"%H:%M:%S") << L"] ENGINE: " << safeMsg << L"\n";

    WORD attr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
    if (isError)
        attr = FOREGROUND_RED | FOREGROUND_INTENSITY;
    else if (isWarn)
        attr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
    else if (isSuccess)
        attr = FOREGROUND_GREEN | FOREGROUND_INTENSITY;
    else if (isDebug)
        attr = FOREGROUND_INTENSITY;

    if (!m_colorEnabled)
        attr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
    SetConsoleTextAttribute(hConsoleOut, attr);
    std::wstring fullStr = fullMsg.str();
    DWORD written;
    WriteConsoleW(hConsoleOut, fullStr.c_str(), static_cast<DWORD>(fullStr.length()), &written, NULL);

    SetConsoleTextAttribute(hConsoleOut, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
#else
    std::string narrowMsg = WideToUtf8(safeMsg);
    std::stringstream fullMsg;
    fullMsg << "[" << std::put_time(&localTm, "%H:%M:%S") << "] ENGINE: " << narrowMsg;
    const char* ansiColor = ANSI_RESET;
    if (isError)
    {
        ansiColor = ANSI_RED_BOLD;
    }
    else if (isWarn)
    {
        ansiColor = ANSI_YELLOW;
    }
    else if (isSuccess)
    {
        ansiColor = ANSI_GREEN_BOLD;
    }
    else if (isDebug)
    {
        ansiColor = ANSI_GRAY;
    }
    // stderr: echoing engine logs on stdout sent every log line back to the
    // engine as a command, which logged "Unknown command", which was echoed...
    std::cerr << (m_colorEnabled ? ansiColor : "") << fullMsg.str() << (m_colorEnabled ? ANSI_RESET : "") << std::endl;
#endif
}

void ConsoleApp::PrintResult(const std::string& result)
{
    std::lock_guard<std::mutex> lock(m_outputMutex);
    const std::string safeResult = ScrubDisplayText(result);

    if (!safeResult.empty())
    {
#ifdef SPARK_PLATFORM_WINDOWS
        if (m_batchMode)
        {
            std::cout << safeResult << std::endl;
            return;
        }
        HANDLE hConsoleOut = DisplayHandle();

        SetConsoleTextAttribute(hConsoleOut, FOREGROUND_GREEN | FOREGROUND_BLUE);

        std::wstring wResult = Utf8ToWide(safeResult);
        DWORD written;
        WriteConsoleW(hConsoleOut, wResult.c_str(), static_cast<DWORD>(wResult.length()), &written, NULL);
        WriteConsoleW(hConsoleOut, L"\n", 1, &written, NULL);

        SetConsoleTextAttribute(hConsoleOut, FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
#else
        // Batch mode reports results on stdout (its CLI contract); interactive
        // results are display text and must stay off the engine command channel.
        if (m_batchMode)
        {
            std::cout << safeResult << std::endl;
        }
        else
        {
            std::cerr << ANSI_CYAN << safeResult << ANSI_RESET << std::endl;
        }
#endif
    }
}

#ifdef SPARK_PLATFORM_WINDOWS
void ConsoleApp::SetConsoleColor(WORD color)
{
    SetConsoleTextAttribute(m_consoleOutput, color);
}
#else
void ConsoleApp::SetConsoleColor(int color)
{
    // On Linux, color is unused - we use ANSI codes directly in output
    (void)color;
}
#endif

void ConsoleApp::ExecuteCommand(const std::string& cmdLine)
{
    if (cmdLine.empty())
    {
        return;
    }

    // Parse command and arguments via the shared parser so quoted arguments
    // (e.g. echo "a b") are preserved as a single token.
    std::string command;
    std::vector<std::string> args;
    if (!CommandParser::ParseCommandLine(cmdLine, command, args))
    {
        return;
    }

    // Pipe keyboard input dispatches registered client commands here. Other
    // pipe commands are forwarded to the engine's SimpleConsole registry.
    PrintResult(m_commandRegistry.ExecuteCommand(command, args));
}

void ConsoleApp::RegisterDefaultCommands()
{
    RegisterCoreCommands();
    RegisterDiagnosticCommands();
    RegisterAliasCommands();
}

void ConsoleApp::RegisterCoreCommands()
{
    m_commandRegistry.RegisterCommand("help", "Show available commands or help for specific command",
                                      "help [command_name]",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          if (args.empty())
                                          {
                                              std::stringstream ss;
                                              ss << "Available Console Commands:\n";
                                              auto commands = m_commandRegistry.GetAllCommands();
                                              for (const auto& cmd : commands)
                                              {
                                                  ss << "  " << cmd.name;
                                                  if (!cmd.description.empty())
                                                  {
                                                      ss << " - " << cmd.description;
                                                  }
                                                  ss << "\n";
                                              }
                                              ss << "\nEngine Commands (forwarded to engine):\n";
                                              ss << "  fps - Show current FPS\n";
                                              ss << "  info - Show engine information\n";
                                              ss << "  memory_info - Show memory information\n";
                                              ss << "  test_assert - Trigger test assertion\n";
                                              ss << "  crash_mode <on|off> - Toggle crash dumps\n";
                                              ss << "\nType 'help <command>' for detailed information about a command.";
                                              return ss.str();
                                          }
                                          else
                                          {
                                              return m_commandRegistry.GetCommandHelp(args[0]);
                                          }
                                      });

    m_commandRegistry.RegisterCommand(
        "clear", "Clear the console screen and refresh display", "clear",
        [this](const std::vector<std::string>& args) -> std::string
        {
            std::lock_guard<std::mutex> lock(m_outputMutex);
#ifdef SPARK_PLATFORM_WINDOWS
            // Display only: stdout carries commands to the engine.
            ClearDisplay();
            const HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
            const bool connected = GetFileType(hStdin) == FILE_TYPE_PIPE;

            WriteDisplay(L"========================================\n");
            WriteDisplay(std::wstring(L"   Spark Engine Console v") + kConsoleVersionW + L"\n");
            WriteDisplay(L"   Console Refreshed\n");
            WriteDisplay(L"========================================\n\n");
            WriteDisplay(connected ? L"Connected to Spark Engine via pipe\n" : L"Running in standalone mode\n");
            WriteDisplay(L"Type 'help' for available commands\n");
            WriteDisplay(L"Type 'info' to test engine connection\n\n");
#else
            std::cerr << "\033[2J\033[H";

            std::cerr << "========================================\n";
            std::cerr << "   Spark Engine Console v" << kConsoleVersion << "\n";
            std::cerr << "   Console Refreshed\n";
            std::cerr << "========================================\n\n";
            std::cerr << (LinuxIsStdinPipe() ? "Connected to Spark Engine via pipe\n" : "Running in standalone mode\n");
            std::cerr << "Type 'help' for available commands\n";
            std::cerr << "Type 'info' to test engine connection\n\n";
            std::cerr.flush();
#endif

            return "";
        });

    m_commandRegistry.RegisterCommand("echo", "Echo back the provided arguments", "echo <message>",
                                      [](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::stringstream ss;
                                          for (size_t i = 0; i < args.size(); ++i)
                                          {
                                              if (i > 0)
                                              {
                                                  ss << " ";
                                              }
                                              ss << args[i];
                                          }
                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("version", "Show console version", "version",
                                      [](const std::vector<std::string>& args) -> std::string
                                      {
                                          return std::string("Spark Engine Console v") + kConsoleVersion +
                                                 "\nFeatures: command aliases, command history\n"
                                                 "Build: Development";
                                      });
}

void ConsoleApp::RegisterDiagnosticCommands()
{
    m_commandRegistry.RegisterCommand(
        "theme", "Select engine log colors", "theme [default|mono]",
        [this](const CommandArgs& args) -> std::string
        {
            if (args.size() > 1 || (!args.empty() && args[0] != "default" && args[0] != "mono"))
            {
                return "Usage: theme [default|mono]";
            }
            std::lock_guard<std::mutex> lock(m_outputMutex);
            if (!args.empty())
            {
                m_colorEnabled = args[0] == "default";
            }
            return m_colorEnabled ? "Engine log theme: default" : "Engine log theme: mono";
        });
    m_commandRegistry.RegisterCommand(
        "filter", "Filter displayed engine logs by case-insensitive text", "filter [text|off]",
        [this](const CommandArgs& args) -> std::string
        {
            std::string filter;
            for (const auto& arg : args)
            {
                if (!filter.empty())
                {
                    filter += ' ';
                }
                filter += arg;
            }
            filter = FoldAscii(std::move(filter));
            std::lock_guard<std::mutex> lock(m_outputMutex);
            if (!args.empty())
            {
                m_logFilter = filter == "off" ? "" : filter;
            }
            return m_logFilter.empty() ? "Engine log filter: off" : "Engine log filter: " + m_logFilter;
        });
    m_commandRegistry.RegisterCommand(
        "export", "Export buffered logs as UTF-8", "export <path>",
        [this](const CommandArgs& args) -> std::string
        {
            if (args.size() != 1)
            {
                return "Usage: export <path>";
            }
            std::deque<std::wstring> snapshot;
            {
                std::lock_guard<std::mutex> lock(m_outputMutex);
                snapshot = m_messageBuffer;
            }
            std::ofstream file(std::filesystem::u8path(args[0]), std::ios::binary | std::ios::trunc);
            if (!file)
            {
                return "Unable to open log export";
            }
            for (const auto& line : snapshot)
            {
                file << WideToUtf8(line) << '\n';
            }
            file.close();
            return file ? "Exported " + std::to_string(snapshot.size()) + " log messages" : "Log export failed";
        });
    m_commandRegistry.RegisterCommand("stats", "Show console buffer, history and alias counts", "stats",
                                      [this](const CommandArgs&) -> std::string
                                      {
                                          std::scoped_lock lock(m_outputMutex, m_historyMutex, m_aliasMutex);
                                          return "Buffered logs: " + std::to_string(m_messageBuffer.size()) +
                                                 "\nHistory entries: " + std::to_string(m_commandHistory.size()) +
                                                 "\nAliases: " + std::to_string(m_aliases.size());
                                      });
    m_commandRegistry.RegisterCommand("status", "Show console status information", "status",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::stringstream ss;
                                          ss << "Spark Engine Debug Console\n";
                                          ss << "Version: " << kConsoleVersion << "\n";
                                          ss << "Commands registered: " << m_commandRegistry.GetAllCommands().size()
                                             << "\n";
                                          size_t historyCount = 0;
                                          {
                                              std::lock_guard<std::mutex> lock(m_historyMutex);
                                              historyCount = m_commandHistory.size();
                                          }
                                          ss << "History entries: " << historyCount << "\n";
                                          size_t bufferSize = 0;
                                          {
                                              std::lock_guard<std::mutex> lock(m_outputMutex);
                                              bufferSize = m_messageBuffer.size();
                                          }
                                          ss << "Buffer size: " << bufferSize << "/" << MAX_BUFFER_SIZE << "\n";
                                          ss << "Connection status: " << (m_running ? "Active" : "Disconnected");
                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("test_connection", "Test connection to engine", "test_connection",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::cout << "info" << std::endl;
                                          std::cout.flush();
                                          return "Test command sent to engine. Check for response above.";
                                      });

    m_commandRegistry.RegisterCommand("diag", "Show console diagnostic information", "diag",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::stringstream ss;
                                          ss << "SparkConsole Diagnostics:\n";
                                          ss << "  Console running: " << (m_running ? "Yes" : "No") << "\n";
                                          ss << "  Commands registered: " << m_commandRegistry.GetAllCommands().size()
                                             << "\n";
                                          size_t bufferSize = 0;
                                          {
                                              std::lock_guard<std::mutex> lock(m_outputMutex);
                                              bufferSize = m_messageBuffer.size();
                                          }
                                          ss << "  Message buffer size: " << bufferSize << "/" << MAX_BUFFER_SIZE
                                             << "\n";

#ifdef SPARK_PLATFORM_WINDOWS
                                          HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
                                          DWORD fileType = GetFileType(hStdin);
                                          ss << "  Input mode: ";
                                          switch (fileType)
                                          {
                                          case FILE_TYPE_CHAR:
                                              ss << "Character device";
                                              break;
                                          case FILE_TYPE_DISK:
                                              ss << "Disk file";
                                              break;
                                          case FILE_TYPE_PIPE:
                                              ss << "Named pipe (connected to engine)";
                                              break;
                                          default:
                                              ss << "Unknown (" << fileType << ")";
                                              break;
                                          }
                                          ss << "\n";
                                          ss << "  Looking for SparkEngine.exe: ";
                                          ss << (std::filesystem::exists("SparkEngine.exe") ? "Found" : "Not found");
#else
            ss << "  Input mode: " << (LinuxIsStdinPipe() ? "Pipe (connected to engine)" : "Terminal (standalone)") << "\n";
            ss << "  Looking for SparkEngine: ";
            ss << (std::filesystem::exists("SparkEngine") ? "Found" : "Not found");
#endif

                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("pipe_test", "Test pipe communication with engine", "pipe_test",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::stringstream ss;
                                          ss << "Pipe Communication Test:\n";

#ifdef SPARK_PLATFORM_WINDOWS
                                          HANDLE hStdin = GetStdHandle(STD_INPUT_HANDLE);
                                          DWORD fileType = GetFileType(hStdin);
                                          bool connected = (fileType == FILE_TYPE_PIPE);
                                          ss << "  Stdin file type: ";
                                          switch (fileType)
                                          {
                                          case FILE_TYPE_CHAR:
                                              ss << "Character device (no pipe)";
                                              break;
                                          case FILE_TYPE_PIPE:
                                              ss << "Named pipe (connected!)";
                                              break;
                                          default:
                                              ss << "Other (" << fileType << ")";
                                              break;
                                          }
#else
            bool connected = LinuxIsStdinPipe();
            ss << "  Stdin type: " << (connected ? "Pipe (connected!)" : "Terminal (no pipe)");
#endif
                                          ss << "\n";

                                          if (connected)
                                          {
                                              ss << "  Sending test command to engine...";
                                              std::cout << "test_engine" << std::endl;
                                              std::cout.flush();
                                              ss << " Sent!\n";
                                              ss << "  Watch for response from engine above.";
                                          }
                                          else
                                          {
                                              ss << "  No pipe connection - cannot send commands to engine";
                                          }

                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("refresh", "Refresh console display", "refresh",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::lock_guard<std::mutex> lock(m_outputMutex);
#ifdef SPARK_PLATFORM_WINDOWS
                                          SetConsoleColor(FOREGROUND_BLUE | FOREGROUND_GREEN | FOREGROUND_INTENSITY);
                                          WriteDisplay(L"\nConsole display refreshed.\n");
                                          SetConsoleColor(FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE);
#else
                                          std::cerr << "\n" << ANSI_CYAN << "Console display refreshed." << ANSI_RESET
                                                    << std::endl;
#endif
                                          return "";
                                      });

    m_commandRegistry.RegisterCommand("uptime", "Show how long the console has been running", "uptime",
                                      [](const std::vector<std::string>& args) -> std::string
                                      {
                                          (void)args;
                                          static auto startTime = std::chrono::steady_clock::now();
                                          auto now = std::chrono::steady_clock::now();
                                          auto uptime =
                                              std::chrono::duration_cast<std::chrono::seconds>(now - startTime);
                                          int h = static_cast<int>(uptime.count()) / 3600;
                                          int m = (static_cast<int>(uptime.count()) % 3600) / 60;
                                          int s = static_cast<int>(uptime.count()) % 60;
                                          std::stringstream ss;
                                          ss << "Console uptime: " << h << "h " << m << "m " << s << "s";
                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("recent", "Show the most recent buffered log messages", "recent [count]",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          size_t requested = 20;
                                          if (!args.empty())
                                          {
                                              try
                                              {
                                                  int parsed = std::stoi(args[0]);
                                                  if (parsed > 0)
                                                  {
                                                      requested = static_cast<size_t>(parsed);
                                                  }
                                              }
                                              catch (...)
                                              {
                                                  return "Usage: recent [positive_count]";
                                              }
                                          }

                                          std::lock_guard<std::mutex> lock(m_outputMutex);
                                          if (m_messageBuffer.empty())
                                          {
                                              return "No buffered log messages.";
                                          }

                                          const size_t start = (m_messageBuffer.size() > requested)
                                                                   ? (m_messageBuffer.size() - requested)
                                                                   : 0;
                                          std::stringstream ss;
                                          ss << "Recent Log Messages (" << (m_messageBuffer.size() - start) << "/"
                                             << m_messageBuffer.size() << "):\n";
                                          for (size_t i = start; i < m_messageBuffer.size(); ++i)
                                          {
                                              const auto& wline = m_messageBuffer[i];
                                              ss << "  " << WideToUtf8(wline) << "\n";
                                          }
                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("search", "Search buffered log messages (case-insensitive)", "search <query>",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          if (args.empty())
                                          {
                                              return "Usage: search <query>";
                                          }

                                          std::string query;
                                          for (size_t i = 0; i < args.size(); ++i)
                                          {
                                              if (i > 0)
                                              {
                                                  query += " ";
                                              }
                                              query += args[i];
                                          }
                                          const std::string lowerQuery = FoldAscii(query);
                                          std::lock_guard<std::mutex> lock(m_outputMutex);
                                          std::stringstream ss;
                                          size_t matchCount = 0;
                                          for (const auto& wline : m_messageBuffer)
                                          {
                                              if (FoldAscii(WideToUtf8(wline)).find(lowerQuery) != std::string::npos)
                                              {
                                                  ++matchCount;
                                                  ss << "  " << WideToUtf8(wline) << "\n";
                                              }
                                          }
                                          if (matchCount == 0)
                                          {
                                              return "No buffered log messages matching '" + query + "'.";
                                          }
                                          return "Matches for '" + query + "' (" + std::to_string(matchCount) + "):\n" +
                                                 ss.str();
                                      });
}

void ConsoleApp::RegisterAliasCommands()
{
    m_commandRegistry.RegisterCommand("history", "Show or clear command history", "history [clear]",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::lock_guard<std::mutex> lock(m_historyMutex);
                                          if (!args.empty() && args[0] == "clear")
                                          {
                                              const size_t removed = m_commandHistory.size();
                                              m_commandHistory.clear();
                                              return "Cleared " + std::to_string(removed) + " history entries.";
                                          }
                                          std::stringstream ss;
                                          ss << "Command History:\n";
                                          for (size_t i = 0; i < m_commandHistory.size(); ++i)
                                          {
                                              ss << "  " << (i + 1) << ": " << m_commandHistory[i] << "\n";
                                          }
                                          return ss.str();
                                      });

    m_commandRegistry.RegisterCommand("aliases", "List command aliases", "aliases", [this](const CommandArgs&)
                                      { return m_commandRegistry.ExecuteCommand("alias", {}); });

    m_commandRegistry.RegisterCommand("alias", "Create or list command aliases", "alias [name] [command]",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::lock_guard<std::mutex> lock(m_aliasMutex);
                                          if (args.empty())
                                          {
                                              if (m_aliases.empty())
                                              {
                                                  return "No aliases defined. Usage: alias <name> <command>";
                                              }
                                              std::stringstream ss;
                                              ss << "Defined Aliases:\n";
                                              for (const auto& pair : m_aliases)
                                              {
                                                  ss << "  " << pair.first << " -> <arguments-redacted>\n";
                                              }
                                              return ss.str();
                                          }
                                          if (args.size() < 2)
                                          {
                                              auto it = m_aliases.find(args[0]);
                                              if (it != m_aliases.end())
                                              {
                                                  return "Alias '" + args[0] + "' -> <arguments-redacted>";
                                              }
                                              return "No alias '" + args[0] + "'. Usage: alias <name> <command>";
                                          }
                                          std::string cmd;
                                          for (size_t i = 1; i < args.size(); ++i)
                                          {
                                              if (i > 1)
                                              {
                                                  cmd += " ";
                                              }
                                              cmd += args[i];
                                          }
                                          m_aliases[args[0]] = cmd;
                                          return "Alias set: " + args[0];
                                      });

    m_commandRegistry.RegisterCommand("unalias", "Remove a command alias", "unalias <name|all>",
                                      [this](const std::vector<std::string>& args) -> std::string
                                      {
                                          std::lock_guard<std::mutex> lock(m_aliasMutex);
                                          if (args.empty())
                                          {
                                              return "Usage: unalias <name|all>";
                                          }
                                          if (args[0] == "all")
                                          {
                                              size_t count = m_aliases.size();
                                              m_aliases.clear();
                                              return "Removed " + std::to_string(count) + " aliases";
                                          }
                                          if (m_aliases.erase(args[0]) > 0)
                                          {
                                              return "Alias removed: " + args[0];
                                          }
                                          return "No alias '" + args[0] + "' found";
                                      });

    // Set default aliases
    m_aliases["cls"] = "clear";
    m_aliases["q"] = "exit";
    m_aliases["h"] = "help";
    m_aliases["hist"] = "history";
    m_aliases["tc"] = "test_connection";
    m_aliases["pt"] = "pipe_test";
}

void ConsoleApp::AddToHistory(const std::string& typedLine, const std::string& resolvedLine)
{
    // Only a console-local command's arguments are known to be secret-free;
    // engine commands may be credential commands (see ConsoleHistoryPolicy.h).
    std::string resolvedName;
    CommandArgs resolvedArgs;
    const bool argumentsTrusted = CommandParser::ParseCommandLine(resolvedLine, resolvedName, resolvedArgs) &&
                                  resolvedName != "alias" && m_commandRegistry.HasCommand(resolvedName);
    const std::string cmd = ConsoleHistoryPolicy::EntryFor(typedLine, argumentsTrusted);
    if (cmd.empty())
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_historyMutex);

    if (!m_commandHistory.empty() && m_commandHistory.back() == cmd)
    {
        return;
    }

    m_commandHistory.push_back(cmd);

    const size_t MAX_HISTORY = 100;
    if (m_commandHistory.size() > MAX_HISTORY)
    {
        m_commandHistory.erase(m_commandHistory.begin());
    }
}
