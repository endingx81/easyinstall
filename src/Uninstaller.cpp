#include "Uninstaller.h"
#include "InstallerWizard.h"
#include "Resource.h"
#include "Theme.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <tlhelp32.h>
#include <vector>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "comctl32.lib")

// 관리자 권한 프로세스 제어를 위한 디버그 권한 활성화
static bool enableDebugPrivilege() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        return false;
    }
    LUID luid;
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
        CloseHandle(hToken);
        return false;
    }
    TOKEN_PRIVILEGES tp;
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    DWORD dwErr = GetLastError();
    CloseHandle(hToken);
    return (ok && dwErr != ERROR_NOT_ALL_ASSIGNED);
}

struct UninstCloseContext {
    DWORD pid;
    std::vector<HWND> hwnds;
};

static BOOL CALLBACK EnumWindowsUninstProc(HWND hWnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<UninstCloseContext*>(lParam);
    DWORD wndPid = 0;
    GetWindowThreadProcessId(hWnd, &wndPid);
    if (wndPid == ctx->pid && IsWindowVisible(hWnd)) {
        ctx->hwnds.push_back(hWnd);
    }
    return TRUE;
}

// 대상 설치 폴더에서 실행 중인 모든 프로세스(PID) 검색
static std::vector<DWORD> findProcessesInDir(const std::wstring& targetDir) {
    std::vector<DWORD> pids;
    DWORD currentPid = GetCurrentProcessId();

    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE) return pids;

    std::wstring normTargetDir = targetDir;
    while (!normTargetDir.empty() && (normTargetDir.back() == L'\\' || normTargetDir.back() == L'/')) {
        normTargetDir.pop_back();
    }
    for (wchar_t& c : normTargetDir) c = towlower(c);

    PROCESSENTRY32W pe = { sizeof(pe) };
    if (Process32FirstW(hSnap, &pe)) {
        do {
            if (pe.th32ProcessID == currentPid || pe.th32ProcessID <= 4) {
                continue;
            }

            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (hProc) {
                wchar_t fullPath[MAX_PATH] = { 0 };
                DWORD size = MAX_PATH;
                if (QueryFullProcessImageNameW(hProc, 0, fullPath, &size)) {
                    std::wstring lowerFullPath = fullPath;
                    for (wchar_t& c : lowerFullPath) c = towlower(c);

                    if (!normTargetDir.empty() && lowerFullPath.find(normTargetDir) == 0) {
                        pids.push_back(pe.th32ProcessID);
                    }
                }
                CloseHandle(hProc);
            }
        } while (Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
    return pids;
}

// 대상 설치 폴더에서 실행 중인 프로세스 일괄 안전 종료
static void terminateProcessesInDir(const std::wstring& targetDir) {
    enableDebugPrivilege();
    std::vector<DWORD> pids = findProcessesInDir(targetDir);
    for (DWORD pid : pids) {
        // 1. WM_CLOSE 정상 종료 시도
        UninstCloseContext ctx = { pid, {} };
        EnumWindows(EnumWindowsUninstProc, reinterpret_cast<LPARAM>(&ctx));
        for (HWND hWnd : ctx.hwnds) {
            SendMessageTimeoutW(hWnd, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG, 500, nullptr);
        }

        // 2. 프로세스 핸들 열기 및 강제 종료
        HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (hProc) {
            DWORD waitRes = WaitForSingleObject(hProc, 1500);
            if (waitRes != WAIT_OBJECT_0) {
                TerminateProcess(hProc, 0);
                WaitForSingleObject(hProc, 2000);
            }
            CloseHandle(hProc);
        }
    }

    // 드라이버 서비스(WinDivert 등) 잔여 서비스 정리 (제거 시 .sys 드라이버 잠금 방지)
    SC_HANDLE hSCM = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (hSCM) {
        const wchar_t* services[] = { L"WinDivert1.4", L"WinDivert", L"GoodbyeDPI" };
        for (const wchar_t* name : services) {
            SC_HANDLE hSvc = OpenServiceW(hSCM, name, SERVICE_STOP | DELETE);
            if (hSvc) {
                SERVICE_STATUS status;
                ControlService(hSvc, SERVICE_CONTROL_STOP, &status);
                DeleteService(hSvc);
                CloseServiceHandle(hSvc);
            }
        }
        CloseServiceHandle(hSCM);
    }

    if (!pids.empty()) {
        Sleep(300);
    }
}

static bool safeDeleteFile(const std::wstring& filePath, int retries = 5, int delayMs = 50) {
    SetFileAttributesW(filePath.c_str(), FILE_ATTRIBUTE_NORMAL);
    for (int i = 0; i < retries; ++i) {
        if (DeleteFileW(filePath.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        Sleep(delayMs);
    }

    // 파일이 프로세스(탐색기 등)에 잠겨있는 경우: .deleted로 리네임 후 시스템 재부팅 시 삭제 예약
    std::wstring tempDel = filePath + L".deleted_" + std::to_wstring(GetTickCount64());
    if (MoveFileExW(filePath.c_str(), tempDel.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(tempDel.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        return true;
    }

    // 이름 변경도 안 될 경우 원본 파일 자체를 재부팅 시 삭제 예약
    MoveFileExW(filePath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return false;
}

static bool safeRemoveDirectory(const std::wstring& dirPath, int retries = 5, int delayMs = 50) {
    SetFileAttributesW(dirPath.c_str(), FILE_ATTRIBUTE_NORMAL);
    for (int i = 0; i < retries; ++i) {
        if (RemoveDirectoryW(dirPath.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        Sleep(delayMs);
    }
    // 잔여 파일 예약으로 인해 디렉터리가 즉시 삭제되지 않는 경우 디렉터리도 재부팅 시 삭제 예약
    MoveFileExW(dirPath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return false;
}

static void deleteDirectoryRecursive(const std::wstring& dirPath) {
    // 1. Windows Shell의 공식 폴더 삭제 API(SHFileOperationW) 우선 시도 (더블 널 종료 필요)
    std::vector<wchar_t> doubleNullPath(dirPath.size() + 2, 0);
    wmemcpy(doubleNullPath.data(), dirPath.c_str(), dirPath.size());

    SHFILEOPSTRUCTW sfo = { 0 };
    sfo.wFunc = FO_DELETE;
    sfo.pFrom = doubleNullPath.data();
    sfo.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    if (SHFileOperationW(&sfo) == 0 && !PathFileExistsW(dirPath.c_str())) {
        return;
    }

    // 2. 수동 재귀 삭제 폴백
    std::wstring searchPattern = dirPath + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(searchPattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;

            std::wstring itemPath = dirPath + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                deleteDirectoryRecursive(itemPath);
            } else {
                safeDeleteFile(itemPath);
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    safeRemoveDirectory(dirPath, 15, 100);
}

static void removeShortcutsAndRegistry(const std::wstring& appName, EasyInstallScope scope) {
    // 1. 바탕화면 바로가기 삭제 (User & Common)
    const int desktopCsidls[] = { CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY };
    for (int csidl : desktopCsidls) {
        wchar_t desktopDir[MAX_PATH];
        if (SHGetSpecialFolderPathW(nullptr, desktopDir, csidl, FALSE)) {
            std::wstring deskLnk = std::wstring(desktopDir) + L"\\" + appName + L".lnk";
            if (PathFileExistsW(deskLnk.c_str())) {
                DeleteFileW(deskLnk.c_str());
            }
        }
    }

    // 2. 시작 메뉴 바로가기 및 프로그램 폴더 삭제 (User & Common)
    const int programCsidls[] = { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS };
    for (int csidl : programCsidls) {
        wchar_t programsDir[MAX_PATH];
        if (SHGetSpecialFolderPathW(nullptr, programsDir, csidl, FALSE)) {
            std::wstring menuDir = std::wstring(programsDir) + L"\\" + appName;
            if (PathFileExistsW(menuDir.c_str())) {
                deleteDirectoryRecursive(menuDir);
            }
            std::wstring singleLnk = std::wstring(programsDir) + L"\\" + appName + L".lnk";
            if (PathFileExistsW(singleLnk.c_str())) {
                DeleteFileW(singleLnk.c_str());
            }
        }
    }

    // 3. 제어판 등록 정보 삭제 (HKLM & HKCU)
    const HKEY roots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    for (HKEY hRoot : roots) {
        std::wstring subKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + appName;
        RegDeleteKeyW(hRoot, subKey.c_str());
    }

    // 4. 셸 아이콘 및 바로가기 변경 알림
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

static INT_PTR CALLBACK UninstDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    static PackageMeta s_meta;
    static HFONT s_hTitleFont = nullptr;

    INT_PTR themeResult;
    if (EasyTheme::HandleMessage(hDlg, msg, wParam, lParam, themeResult)) return themeResult;
    switch (msg) {
    case WM_INITDIALOG: {
        PackageMeta* pMeta = reinterpret_cast<PackageMeta*>(lParam);
        if (pMeta) {
            s_meta = *pMeta;
        }

        SetWindowTextW(hDlg, (s_meta.appName + L" 제거").c_str());
        SetDlgItemTextW(hDlg, IDC_STATIC_UNINST_TITLE, (s_meta.appName + L" 프로그램을 컴퓨터에서 완전히 제거하시겠습니까?").c_str());
        SendDlgItemMessageW(hDlg, IDC_PROGRESS_UNINSTALL, PBM_SETRANGE32, 0, 100);

        // 12pt Bold 타이틀 폰트 생성 및 적용 (DPI 대응)
        UINT dpi = 96;
        typedef UINT(WINAPI* GetDpiForWindowProc)(HWND);
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32) {
            auto pGetDpi = reinterpret_cast<GetDpiForWindowProc>(GetProcAddress(hUser32, "GetDpiForWindow"));
            if (pGetDpi) dpi = pGetDpi(hDlg);
        }
        // 제목이 컨트롤 폭을 넘으면 끝 글자가 잘리므로 들어갈 때까지 폰트를 줄인다.
        HWND hTitle = GetDlgItem(hDlg, IDC_STATIC_UNINST_TITLE);
        RECT titleRc;
        GetClientRect(hTitle, &titleRc);
        std::wstring titleText = s_meta.appName + L" 프로그램을 컴퓨터에서 완전히 제거하시겠습니까?";
        for (int pt = 11; pt >= 8; --pt) {
            int titleHeight = -MulDiv(pt, dpi, 72);
            s_hTitleFont = CreateFontW(
                titleHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"맑은 고딕"
            );
            if (!s_hTitleFont || pt == 8) break;
            HDC dc = GetDC(hTitle);
            HGDIOBJ oldFont = SelectObject(dc, s_hTitleFont);
            SIZE sz{};
            GetTextExtentPoint32W(dc, titleText.c_str(),
                                  static_cast<int>(titleText.size()), &sz);
            SelectObject(dc, oldFont);
            ReleaseDC(hTitle, dc);
            if (sz.cx <= titleRc.right - titleRc.left) break;
            DeleteObject(s_hTitleFont);
            s_hTitleFont = nullptr;
        }
        if (s_hTitleFont) {
            SendDlgItemMessageW(hDlg, IDC_STATIC_UNINST_TITLE, WM_SETFONT, reinterpret_cast<WPARAM>(s_hTitleFont), TRUE);
        }
        EasyTheme::Apply(hDlg, {IDC_STATIC_UNINST_DESC, IDC_STATIC_UNINST_STATUS});
        return TRUE;
    }

    case WM_COMMAND: {
        WORD id = LOWORD(wParam);
        if (id == IDC_BTN_UNINST_START) {
            EnableWindow(GetDlgItem(hDlg, IDC_BTN_UNINST_START), FALSE);
            EnableWindow(GetDlgItem(hDlg, IDC_BTN_UNINST_CANCEL), FALSE);

            SendDlgItemMessageW(hDlg, IDC_PROGRESS_UNINSTALL, PBM_SETPOS, 20, 0);
            SetDlgItemTextW(hDlg, IDC_STATIC_UNINST_STATUS, L"임시 작업자 프로세스 준비 중...");

            // 현재 실행 파일 및 디렉터리
            wchar_t selfExe[MAX_PATH];
            GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
            wchar_t installDir[MAX_PATH];
            wcscpy_s(installDir, selfExe);
            PathRemoveFileSpecW(installDir);

            // 실행 중인 프로그램 감지 및 사용자 안내
            std::vector<DWORD> running = findProcessesInDir(installDir);
            if (!running.empty()) {
                std::wstring msg = s_meta.appName + L" 프로그램 또는 관련 프로세스가 현재 실행 중입니다.\n\n프로그램을 완전히 제거하기 위해 실행 중인 프로세스를 자동으로 종료하고 계속 진행하시겠습니까?";
                int choice = MessageBoxW(hDlg, msg.c_str(), L"실행 중인 프로그램 감지", MB_YESNO | MB_ICONQUESTION);
                if (choice != IDYES) {
                    EnableWindow(GetDlgItem(hDlg, IDC_BTN_UNINST_START), TRUE);
                    EnableWindow(GetDlgItem(hDlg, IDC_BTN_UNINST_CANCEL), TRUE);
                    SendDlgItemMessageW(hDlg, IDC_PROGRESS_UNINSTALL, PBM_SETPOS, 0, 0);
                    SetDlgItemTextW(hDlg, IDC_STATIC_UNINST_STATUS, L"제거가 취소되었습니다.");
                    return TRUE;
                }
                terminateProcessesInDir(installDir);
            }

            // 임시 폴더에 복제
            wchar_t tempDir[MAX_PATH];
            GetTempPathW(MAX_PATH, tempDir);
            wchar_t tempExe[MAX_PATH];
            swprintf_s(tempExe, MAX_PATH, L"%seasyinstall_uninst_%u.exe", tempDir, GetTickCount());

            if (!CopyFileW(selfExe, tempExe, FALSE)) {
                MessageBoxW(hDlg, L"임시 제거 프로그램을 생성하지 못했습니다.", L"오류", MB_OK | MB_ICONERROR);
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }

            // 임시 exe를 --uninstall-worker 모드로 실행
            DWORD currentPid = GetCurrentProcessId();
            std::wstring args = L"--uninstall-worker \"" + std::wstring(installDir) + L"\" \"" + s_meta.appName + L"\" " + std::to_wstring(static_cast<int>(s_meta.defaultScope)) + L" " + std::to_wstring(currentPid) + L" " + (s_meta.runRegisterCommand ? L"1" : L"0");
            
            SHELLEXECUTEINFOW sei = { sizeof(sei) };
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.hwnd = hDlg;
            sei.lpVerb = (s_meta.defaultScope == EasyInstallScope::PerMachine) ? L"runas" : L"open";
            sei.lpFile = tempExe;
            sei.lpParameters = args.c_str();
            sei.lpDirectory = tempDir; // 현재 설치 폴더 잠금 방지를 위해 작업 디렉터리를 임시 폴더로 격리
            sei.nShow = SW_SHOW;

            if (ShellExecuteExW(&sei)) {
                EndDialog(hDlg, IDOK);
            } else {
                DeleteFileW(tempExe);
                MessageBoxW(hDlg, L"제거 프로세스를 시작할 수 없습니다.", L"오류", MB_OK | MB_ICONERROR);
                EndDialog(hDlg, IDCANCEL);
            }
            return TRUE;
        }

        if (id == IDC_BTN_UNINST_CANCEL || id == IDCANCEL) {
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;
    }

    case WM_DESTROY: {
        if (s_hTitleFont) {
            DeleteObject(s_hTitleFont);
            s_hTitleFont = nullptr;
        }
        return TRUE;
    }
    }
    return FALSE;
}

int Uninstaller::run(HINSTANCE hInstance, const std::wstring& cmdLine) {
    // 1. 만약 --uninstall-worker 인자가 있다면 (임시 폴더에서 실행된 실제 삭제 루틴)
    if (cmdLine.find(L"--uninstall-worker") != std::wstring::npos) {
        int argc = 0;
        wchar_t** argv = CommandLineToArgvW(cmdLine.c_str(), &argc);
        if (argv) {
            int workerIdx = -1;
            for (int i = 0; i < argc; ++i) {
                if (wcscmp(argv[i], L"--uninstall-worker") == 0) {
                    workerIdx = i;
                    break;
                }
            }

            if (workerIdx >= 0 && (workerIdx + 2) < argc) {
                // 워커 프로세스 작업 디렉터리를 즉시 임시 폴더로 전환 (대상 폴더 디렉터리 잠금 해제)
                wchar_t tempDir[MAX_PATH] = { 0 };
                GetTempPathW(MAX_PATH, tempDir);
                SetCurrentDirectoryW(tempDir);

                std::wstring targetDir = argv[workerIdx + 1];
                std::wstring appName = argv[workerIdx + 2];
                EasyInstallScope scope = EasyInstallScope::PerMachine;
                if (workerIdx + 3 < argc) {
                    scope = static_cast<EasyInstallScope>(_wtoi(argv[workerIdx + 3]));
                }
                DWORD parentPid = 0;
                if (workerIdx + 4 < argc) {
                    parentPid = static_cast<DWORD>(_wtoi(argv[workerIdx + 4]));
                }
                // --unregister 호출 여부 (opt-in, 인자가 없으면 호출하지 않음)
                bool runUnregister = false;
                if (workerIdx + 5 < argc) {
                    runUnregister = (_wtoi(argv[workerIdx + 5]) != 0);
                }

                // 부모 프로세스(uninstall.exe)가 완전히 종료되어 파일 핸들을 놓을 때까지 대기
                if (parentPid > 0) {
                    HANDLE hParent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
                    if (hParent) {
                        WaitForSingleObject(hParent, 5000);
                        CloseHandle(hParent);
                    }
                }
                Sleep(500);

                // 1. 메인 실행 파일 등록 해제 명령 실행 (--register opt-in 프로그램만)
                std::wstring mainExe = targetDir + L"\\" + appName + L".exe";
                if (!PathFileExistsW(mainExe.c_str())) {
                    // 폴더 내 첫 번째 .exe (uninstall.exe 제외) 탐색
                    WIN32_FIND_DATAW wfd;
                    HANDLE hFind = FindFirstFileW((targetDir + L"\\*.exe").c_str(), &wfd);
                    if (hFind != INVALID_HANDLE_VALUE) {
                        do {
                            if (_wcsicmp(wfd.cFileName, L"uninstall.exe") != 0 &&
                                _wcsicmp(wfd.cFileName, L"easyinstall.exe") != 0) {
                                mainExe = targetDir + L"\\" + wfd.cFileName;
                                break;
                            }
                        } while (FindNextFileW(hFind, &wfd));
                        FindClose(hFind);
                    }
                }

                if (runUnregister && PathFileExistsW(mainExe.c_str())) {
                    std::wstring unregCmd = L"\"" + mainExe + L"\" --unregister";
                    STARTUPINFOW si = { sizeof(si) };
                    PROCESS_INFORMATION pi = { 0 };
                    if (CreateProcessW(nullptr, const_cast<wchar_t*>(unregCmd.c_str()), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, targetDir.c_str(), &si, &pi)) {
                        WaitForSingleObject(pi.hProcess, 5000);
                        CloseHandle(pi.hProcess);
                        CloseHandle(pi.hThread);
                    }
                }

                // 2. EasyZip / EasyPic 정적 셸 동사 및 셸 확장 레지스트리 키 완벽 삭제 (Fail-safe)
                static const wchar_t* easyZipPurgeKeys[] = {
                    L"Software\\Classes\\Directory\\Background\\shell\\EasyZip.NewFolder",
                    L"Software\\Classes\\Directory\\shell\\EasyZip.NewFolder",
                    L"Software\\Classes\\Directory\\shell\\EasyZip.Compress",
                    L"Software\\Classes\\Directory\\Background\\shellex\\ContextMenuHandlers\\EasyZip",
                    L"Software\\Classes\\Directory\\shellex\\ContextMenuHandlers\\EasyZip",
                    L"Software\\Classes\\Folder\\shellex\\ContextMenuHandlers\\EasyZip",
                    L"Software\\Classes\\*\\shell\\EasyZip.NewFolder",
                    L"Software\\Classes\\*\\shell\\EasyZip.Compress",
                    L"Software\\Classes\\*\\shellex\\ContextMenuHandlers\\EasyZip",
                    L"Software\\Classes\\DesktopBackground\\shell\\EasyZip.NewFolder",
                    L"Software\\Classes\\EasyZip.Archive",
                    L"Software\\Classes\\CLSID\\{D8F2A385-4C3D-4B9F-8349-3A65C82A4D10}",
                    L"Software\\EasyZip",
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\EasyZip.exe",
                    L"Software\\Classes\\SystemFileAssociations\\image\\ShellEx\\ContextMenuHandlers\\EasyPic",
                    L"Software\\Classes\\SystemFileAssociations\\image\\shell\\EasyPic",
                    L"Software\\Classes\\CLSID\\{C6362C0B-9764-4CE1-B34D-EA5970696301}",
                    L"Software\\EasyPic",
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\EasyPic.exe"
                };
                for (const auto* k : easyZipPurgeKeys) {
                    RegDeleteTreeW(HKEY_CURRENT_USER, k);
                    RegDeleteTreeW(HKEY_LOCAL_MACHINE, k);
                }

                // 2-1. Windows 기본 압축 풀기 메뉴 차단 해제 및 EasyZip Approved 제거 (Fail-safe 복원: HKLM + HKCU)
                static const wchar_t* unblockClsids[] = {
                    L"{b8cdcb65-b1bf-4b42-9428-1dfdb7ee92af}",
                    L"{EE07CEF5-3441-4CFB-870A-4002C724783A}"
                };
                const HKEY unblockRoots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
                for (HKEY r : unblockRoots) {
                    HKEY hBlockedKey = NULL;
                    if (RegOpenKeyExW(r, L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Blocked", 0, KEY_WRITE, &hBlockedKey) == ERROR_SUCCESS) {
                        for (const auto* clsid : unblockClsids) {
                            RegDeleteValueW(hBlockedKey, clsid);
                        }
                        RegCloseKey(hBlockedKey);
                    }

                    HKEY hApprovedKey = NULL;
                    if (RegOpenKeyExW(r, L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved", 0, KEY_WRITE, &hApprovedKey) == ERROR_SUCCESS) {
                        RegDeleteValueW(hApprovedKey, L"{D8F2A385-4C3D-4B9F-8349-3A65C82A4D10}");
                        RegCloseKey(hApprovedKey);
                    }
                }

                // 3. 설치 폴더 내 남아있는 모든 프로세스(워커, 백그라운드 프로세스 등) 일괄 강제 종료
                terminateProcessesInDir(targetDir);
                Sleep(100);

                // 4. 바로가기 및 레지스트리 제거
                removeShortcutsAndRegistry(appName, scope);

                // 5. 설치 디렉터리 내 파일 제거 (탐색기 프로세스를 절대 강제 종료하지 않고 재부팅 삭제 예약 활용)
                if (!targetDir.empty() && PathFileExistsW(targetDir.c_str())) {
                    deleteDirectoryRecursive(targetDir);
                }

                // 6. 셸 새로고침 알림 (탐색기 종료 없이 알림만 발행하여 우클릭 메뉴 즉각 갱신)
                SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);

                // 사용자 알림
                MessageBoxW(nullptr, (appName + L" 프로그램이 컴퓨터에서 성공적으로 제거되었습니다.").c_str(), L"제거 완료", MB_OK | MB_ICONINFORMATION);

                // 자기 자신(임시 파일) 자폭 삭제 명령 실행
                wchar_t selfExe[MAX_PATH];
                GetModuleFileNameW(nullptr, selfExe, MAX_PATH);

                std::wstring cmd = L"/c timeout /t 1 /nobreak > NUL & del /f /q \"" + std::wstring(selfExe) + L"\"";
                ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd.c_str(), nullptr, SW_HIDE);

                LocalFree(argv);
                return 0;
            }
            LocalFree(argv);
        }
    }

    // 2. 일반 --uninstall 인자 또는 직접 실행된 경우: 사용자에게 확인 다이얼로그 표시
    PackageMeta meta;
    EasyInstallFooter footer;
    if (!InstallerWizard::detectPayload(meta, footer)) {
        // 푸터가 없으면 폴더명 기반 기본값 생성
        wchar_t selfPath[MAX_PATH];
        GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
        PathRemoveFileSpecW(selfPath);
        meta.appName = PathFindFileNameW(selfPath);
        meta.defaultScope = EasyInstallScope::PerMachine;
    }

    DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_UNINSTALL_DIALOG), nullptr, UninstDlgProc, reinterpret_cast<LPARAM>(&meta));
    return 0;
}
