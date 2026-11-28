typedef void *HANDLE;
__declspec(dllimport) HANDLE GetStdHandle(int n);
__declspec(dllimport) int WriteFile(HANDLE h, const void *buf, unsigned int len, unsigned int *written, void *ov);
__declspec(dllimport) void ExitProcess(unsigned int code);
__declspec(dllimport) unsigned int GetTickCount(void);

void entry(void)
{
    unsigned int written = 0;
    HANDLE out = GetStdHandle(-11);
    const char msg[] = "Hello from a real Windows PE running under XinM_OS.\r\n";
    WriteFile(out, msg, sizeof(msg) - 1, &written, 0);
    ExitProcess(0);
}
