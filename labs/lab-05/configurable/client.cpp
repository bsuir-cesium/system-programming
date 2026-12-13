#include <windows.h>
#include <iostream>
#include <string>
#include "common_defs.h"

// Флаг остановки основного цикла.
static volatile bool g_IsRunning = true;

// Ctrl+C и закрытие консоли запрашивают выход.
static BOOL WINAPI SignalHandler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_CLOSE_EVENT) {
        g_IsRunning = false;
        return TRUE;
    }
    return FALSE;
}

// Управление процессом Y и его дескрипторами.
class SubprocessManager {
public:
    SubprocessManager() {
        // Сбрасываем сохранённые дескрипторы и PID.
        ZeroMemory(&m_pi, sizeof(m_pi));
    }

    // При уничтожении объекта завершаем Y.
    ~SubprocessManager() {
        Terminate();
    }

    bool Launch(const std::wstring& commandLine) {
        // Повторно Y не запускаем.
        if (m_pi.hProcess != NULL) return false;

        // Параметры запуска; обязательно указываем размер структуры.
        STARTUPINFOW si = { sizeof(si) };
        // CreateProcessW нужен изменяемый буфер команды.
        std::wstring mutableCmd = commandLine;

        // Создаём Y; дескрипторы и PID попадут в m_pi.
        BOOL success = CreateProcessW(
            NULL,
            // Команда Y вместе с её аргументами.
            &mutableCmd[0],
            NULL,
            NULL,
            FALSE,
            0,
            NULL,
            NULL,
            &si,
            // Результат: дескрипторы процесса, потока и их ID.
            &m_pi
        );

        if (!success) {
            std::wcout << L"[!] Ошибка запуска подпроцесса. Код: " << GetLastError() << std::endl;
            return false;
        }

        std::wcout << L"[+] Процесс Y запущен (PID: " << m_pi.dwProcessId << L")" << std::endl;
        return true;
    }

    void Terminate() {
        // Если Y не запускали, завершать нечего.
        if (m_pi.hProcess == NULL) return;

        // Принудительно завершаем Y.
        TerminateProcess(m_pi.hProcess, 0);
        // Ждём завершения не более 2 секунд.
        WaitForSingleObject(m_pi.hProcess, 2000);

        // Освобождаем дескриптор основного потока Y.
        CloseHandle(m_pi.hThread);
        // Освобождаем дескриптор самого Y.
        CloseHandle(m_pi.hProcess);
        // Сбрасываем сохранённые дескрипторы и PID.
        ZeroMemory(&m_pi, sizeof(m_pi));

        std::wcout << L"[-] Процесс Y завершен." << std::endl;
    }

    // Проверяем дескриптор, а не фактическое состояние Y.
    bool IsActive() const {
        return m_pi.hProcess != NULL;
    }

private:
    // Дескрипторы и идентификаторы запущенного Y.
    PROCESS_INFORMATION m_pi;
};

// Шаг 5 README: клиент и реакция на события.
int wmain(int argc, wchar_t* argv[]) {
    setlocale(LC_ALL, "");

    // Нужны имя X и команда Y.
    if (argc < 3) {
        std::wcout << L"Использование: " << argv[0] << L" <имя_X.exe> <команда_Y>" << std::endl;
        return 1;
    }

    // Первый аргумент — имя exe процесса X.
    std::wstring targetName = argv[1];
    // Второй — вся команда Y; аргументы передают в кавычках.
    std::wstring payloadCmd = argv[2];

    // Подключаемся к устройству драйвера.
    HANDLE hDevice = CreateFileW(
        // Путь \\.\ProcSupervisor из общего заголовка.
        DEV_USER_PATH,
        // Разрешаем отправку настроек и получение событий.
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        // Устройство должно быть уже создано драйвером.
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED, // Асинхронный ввод/вывод
        NULL
    );

    // Без подключения продолжить работу нельзя.
    if (hDevice == INVALID_HANDLE_VALUE) {
        std::wcout << L"[!] Не удалось подключиться к драйверу. Код ошибки: " << GetLastError() << std::endl;
        return 1;
    }

    // Подключаем обработчик остановки консоли.
    SetConsoleCtrlHandler(SignalHandler, TRUE);

    // Готовим настройки наблюдения для драйвера.
    WATCH_CONFIG config = {};
    // Копируем имя X с ограничением длины.
    wcsncpy_s(config.TargetProcess, MAX_EXE_NAME_LEN, targetName.c_str(), _TRUNCATE);

    DWORD bytesReturned = 0;
    // START передаёт драйверу выбранное имя X.
    if (!DeviceIoControl(hDevice, IOCTL_SUPERVISE_START, &config, sizeof(config), NULL, 0, &bytesReturned, NULL)) {
        std::wcout << L"[!] Не удалось передать параметры отслеживания." << std::endl;
        // Закрываем подключение к драйверу.
        CloseHandle(hDevice);
        return 1;
    }

    std::wcout << L"[*] Мониторинг запущен для: " << targetName << std::endl;

    // Здесь будем хранить запущенный Y.
    SubprocessManager processY;
    // Состояние асинхронного запроса ожидания.
    OVERLAPPED ov = {};
    // Драйвер завершит запрос — событие станет сигнальным.
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    // Работаем до сигнала остановки.
    while (g_IsRunning) {
        // Сюда драйвер запишет событие и PID.
        WATCH_RESPONSE response = {};
        // Сбрасываем сигнал от предыдущего запроса.
        ResetEvent(ov.hEvent);

        // Отправляем запрос ожидания события X.
        BOOL ioResult = DeviceIoControl(
            hDevice,
            // POLL_EVENT откладывается в драйвере до события.
            IOCTL_SUPERVISE_POLL_EVENT,
            NULL,
            0,
            // Буфер для ответа драйвера.
            &response,
            sizeof(response),
            NULL,
            // Разрешаем запросу завершиться позже.
            &ov
        );

        // ERROR_IO_PENDING означает ожидание, а не сбой.
        if (!ioResult && GetLastError() != ERROR_IO_PENDING) {
            std::wcout << L"[!] Ошибка запроса опроса событий." << std::endl;
            break;
        }

        // Работаем до сигнала остановки.
        while (g_IsRunning) {
            // Ждём по 200 мс, чтобы замечать Ctrl+C.
            DWORD waitStatus = WaitForSingleObject(ov.hEvent, 200);
            // Событие сработало: запрос завершён.
            if (waitStatus == WAIT_OBJECT_0) {
                break;
            }
        }

        if (!g_IsRunning) {
            // Запрашиваем отмену; её поддержка в драйвере неполная.
            CancelIo(hDevice);
            break;
        }

        // Проверяем итог запроса и получаем число байтов ответа.
        if (!GetOverlappedResult(hDevice, &ov, &bytesReturned, FALSE)) {
            continue;
        }

        // Запуск X → запуск Y.
        if (response.Action == ACTION_SPAWNED) {
            std::wcout << L"[i] Обнаружен старт X (PID: " << response.ProcessIdentifier << L")" << std::endl;
            // Не создаём второй Y, если дескриптор уже есть.
            if (!processY.IsActive()) {
                processY.Launch(payloadCmd);
            }
        // Завершение X → завершение Y.
        } else if (response.Action == ACTION_TERMINATED) {
            std::wcout << L"[i] Обнаружено завершение X (PID: " << response.ProcessIdentifier << L")" << std::endl;
            processY.Terminate();
        }
    }

    processY.Terminate();
    // Шаг 6 README: отключаем наблюдение в драйвере.
    DeviceIoControl(hDevice, IOCTL_SUPERVISE_STOP, NULL, 0, NULL, 0, &bytesReturned, NULL);

    // Освобождаем событие ожидания.
    CloseHandle(ov.hEvent);
    // Закрываем подключение к драйверу.
    CloseHandle(hDevice);
    std::wcout << L"[*] Работа завершена." << std::endl;

    return 0;
}
