// CRT-free Windows updater stub. The patch, a metadata header and the xpatch
// shared library are embedded as one RT_RCDATA resource by `xpatch pack`.
// shortcut: applies plain patches only; --reloc and --fuzzy are rejected.

#ifndef _WIN32
int main() { return 0; }
#else

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>

#include <stdint.h>

typedef int (*ApplyFn)(const uint8_t*, size_t, const uint8_t*, size_t, const void*, uint8_t**, size_t*);
typedef void (*FreeFn)(void*);

namespace {

FreeFn g_free = 0;

struct Context {
  wchar_t title[128];
  wchar_t version[64];
  wchar_t target[MAX_PATH];
  const uint8_t* patch;
  uint32_t patchSize;
  const uint8_t* dll;
  uint32_t dllSize;
  wchar_t targetPath[MAX_PATH];
  wchar_t dllPath[MAX_PATH];
  wchar_t error[256];
};

Context g_context;
alignas(4) unsigned char g_template[2048];

void Copy(void* destination, const void* source, uint32_t size) {
  unsigned char* d = static_cast<unsigned char*>(destination);
  const unsigned char* s = static_cast<const unsigned char*>(source);
  while (size--) *d++ = *s++;
}

uint32_t Read32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}

bool LoadMetadata(Context& context, const uint8_t* data, uint32_t size) {
  if (size < 28 || data[0] != 'X' || data[1] != 'P' || data[2] != 'M' || data[3] != 'D') return false;
  const uint32_t titleLength = Read32(data + 4);
  const uint32_t versionLength = Read32(data + 8);
  const uint32_t targetLength = Read32(data + 12);
  const uint32_t dllLength = Read32(data + 16);
  const uint32_t patchLength = Read32(data + 20);
  uint32_t position = 24;
  if (titleLength + versionLength + targetLength + dllLength + patchLength > size - position) return false;

  const char* utf8 = reinterpret_cast<const char*>(data + position);
  MultiByteToWideChar(65001, 0, utf8, static_cast<int>(titleLength), context.title, 128);
  context.title[127] = 0;
  MultiByteToWideChar(65001, 0, utf8 + titleLength, static_cast<int>(versionLength), context.version, 64);
  context.version[63] = 0;
  MultiByteToWideChar(65001, 0, utf8 + titleLength + versionLength, static_cast<int>(targetLength), context.target,
                      MAX_PATH);
  context.target[MAX_PATH - 1] = 0;
  position += titleLength + versionLength + targetLength;
  context.dll = data + position;
  context.dllSize = dllLength;
  position += dllLength;
  context.patch = data + position;
  context.patchSize = patchLength;
  return true;
}

void ResolveTarget(Context& context) {
  if (context.target[0] == 0 || context.target[0] == L'\\' ||
      (context.target[0] != 0 && context.target[1] == L':'))
    return;
  wchar_t module[MAX_PATH];
  GetModuleFileNameW(0, module, MAX_PATH);
  int end = 0;
  while (module[end] && end < MAX_PATH) ++end;
  while (end > 0 && module[end - 1] != L'\\' && module[end - 1] != L'/') --end;

  wchar_t resolved[MAX_PATH];
  int n = 0;
  for (int i = 0; i < end && n < MAX_PATH - 1; ++i) resolved[n++] = module[i];
  if (n > 0 && resolved[n - 1] != L'\\' && n < MAX_PATH - 1) resolved[n++] = L'\\';
  for (int i = 0; context.target[i] && n < MAX_PATH - 1; ++i) resolved[n++] = context.target[i];
  resolved[n] = 0;
  for (int i = 0; resolved[i]; ++i) context.target[i] = resolved[i];
  context.target[n] = 0;
}

bool ReadFileAll(const wchar_t* path, uint8_t** data, uint32_t* size) {
  HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER length;
  if (!GetFileSizeEx(file, &length) || length.QuadPart < 0 || length.QuadPart > 0x40000000) {
    CloseHandle(file);
    return false;
  }
  const uint32_t count = static_cast<uint32_t>(length.QuadPart);
  uint8_t* buffer = static_cast<uint8_t*>(HeapAlloc(GetProcessHeap(), 0, count ? count : 1));
  if (!buffer) {
    CloseHandle(file);
    return false;
  }
  DWORD read = 0;
  const bool ok = ReadFile(file, buffer, count, &read, 0) != 0 && read == count;
  CloseHandle(file);
  if (!ok) {
    HeapFree(GetProcessHeap(), 0, buffer);
    return false;
  }
  *data = buffer;
  *size = count;
  return true;
}

bool WriteFileAll(const wchar_t* path, const uint8_t* data, uint32_t size) {
  HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool ok = WriteFile(file, data, size, &written, 0) != 0 && written == size;
  CloseHandle(file);
  return ok;
}

void SetError(Context& context, const wchar_t* text) {
  int i = 0;
  for (; text[i] && i < 255; ++i) context.error[i] = text[i];
  context.error[i] = 0;
}

bool PrepareRuntime(Context& context) {
  GetTempPathW(MAX_PATH, context.dllPath);
  lstrcatW(context.dllPath, L"xpatch_runtime.dll");
  if (!WriteFileAll(context.dllPath, context.dll, context.dllSize)) {
    SetError(context, L"cannot write runtime library");
    return false;
  }
  return true;
}

bool RunApply(Context& context, const wchar_t* oldPath, const wchar_t* outputPath) {
  if (!PrepareRuntime(context)) return false;
  if (context.patchSize < 40 || (context.patch[6] & 0x01) != 0) {
    SetError(context, L"this patch uses an unsupported mode for the packed updater");
    return false;
  }

  uint8_t* oldData = 0;
  uint32_t oldSize = 0;
  if (!ReadFileAll(oldPath, &oldData, &oldSize)) {
    SetError(context, L"cannot read the old file");
    return false;
  }

  HMODULE library = LoadLibraryW(context.dllPath);
  if (!library) {
    HeapFree(GetProcessHeap(), 0, oldData);
    SetError(context, L"cannot load runtime library");
    return false;
  }
  ApplyFn apply = reinterpret_cast<ApplyFn>(GetProcAddress(library, "xpatch_apply_with"));
  g_free = reinterpret_cast<FreeFn>(GetProcAddress(library, "xpatch_free"));
  uint8_t* result = 0;
  size_t resultSize = 0;
  const int status = apply ? apply(oldData, oldSize, context.patch, context.patchSize, 0, &result, &resultSize) : -1;
  FreeLibrary(library);
  HeapFree(GetProcessHeap(), 0, oldData);
  if (status != 0 || !result) {
    SetError(context, L"old file checksum mismatch or bad patch");
    return false;
  }

  const bool written = WriteFileAll(outputPath, result, static_cast<uint32_t>(resultSize));
  if (g_free) g_free(result);
  DeleteFileW(context.dllPath);
  if (!written) SetError(context, L"cannot write the output file");
  return written;
}

struct Builder {
  unsigned char* p;
  void Align() {
    while (reinterpret_cast<ULONG_PTR>(p) & 3) *p++ = 0;
  }
  void Put16(unsigned short v) {
    *reinterpret_cast<unsigned short*>(p) = v;
    p += 2;
  }
  void Put32(unsigned long v) {
    *reinterpret_cast<unsigned long*>(p) = v;
    p += 4;
  }
  void Text(const wchar_t* s) {
    if (s) {
      while (*s) Put16(static_cast<unsigned short>(*s++));
    }
    Put16(0);
  }
  void Control(unsigned long style, short x, short y, short width, unsigned short id, unsigned short kind,
               const wchar_t* text) {
    Align();
    Put32(style);
    Put32(0);
    Put16(static_cast<unsigned short>(x));
    Put16(static_cast<unsigned short>(y));
    Put16(static_cast<unsigned short>(width));
    Put16(static_cast<unsigned short>(16));
    Put16(id);
    Put16(0xFFFF);
    Put16(kind);
    Text(text);
    Put16(0);
  }
};

unsigned char* BuildDialog(unsigned char* buffer, unsigned int* size) {
  Builder builder{buffer};
  builder.Put32(0x008500C8UL);  // DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU
  builder.Put32(0x00000008UL);  // WS_EX_ACCEPTFILES
  builder.Put16(8);
  builder.Put16(0);
  builder.Put16(0);
  builder.Put16(260);
  builder.Put16(150);
  builder.Text(0);
  builder.Text(0);
  builder.Text(L"xPatch Update");
  builder.Control(0x50000000UL, 10, 10, 240, 1001, 0x0082, L"title");
  builder.Control(0x50000000UL, 10, 28, 240, 1002, 0x0082, L"version");
  builder.Control(0x50000000UL, 10, 48, 70, 1003, 0x0082, L"Target file:");
  builder.Control(0x50810080UL, 10, 64, 180, 1004, 0x0081, L"");
  builder.Control(0x50010000UL, 196, 64, 54, 1005, 0x0080, L"Browse...");
  builder.Control(0x50010002UL, 10, 90, 240, 1006, 0x0080, L"Create .bak backup");
  builder.Control(0x50010001UL, 10, 120, 110, 1, 0x0080, L"Patch");
  builder.Control(0x50010000UL, 140, 120, 110, 2, 0x0080, L"Cancel");
  *size = static_cast<unsigned int>(builder.p - buffer);
  return buffer;
}

INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  static Context* context = 0;
  if (message == WM_INITDIALOG) {
    context = reinterpret_cast<Context*>(lparam);
    SetDlgItemTextW(window, 1001, context->title);
    SetDlgItemTextW(window, 1002, context->version);
    SetDlgItemTextW(window, 1004, context->targetPath);
    DragAcceptFiles(window, TRUE);
    return TRUE;
  }
  if (message == WM_DROPFILES) {
    HDROP drop = reinterpret_cast<HDROP>(wparam);
    wchar_t file[MAX_PATH];
    if (DragQueryFileW(drop, 0, file, MAX_PATH)) SetDlgItemTextW(window, 1004, file);
    DragFinish(drop);
    return TRUE;
  }
  if (message != WM_COMMAND) return FALSE;

  const unsigned short command = static_cast<unsigned short>(wparam);
  if (command == 1005) {
    wchar_t selected[MAX_PATH];
    selected[0] = 0;
    OPENFILENAMEW dialog;
    for (unsigned char* p = reinterpret_cast<unsigned char*>(&dialog); p < reinterpret_cast<unsigned char*>(&dialog + 1);)
      *p++ = 0;
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFile = selected;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrFilter = L"Executables\0*.exe;*.dll\0All files\0*.*\0\0";
    dialog.Flags = 0x00001000;  // OFN_FILEMUSTEXIST
    if (GetOpenFileNameW(&dialog)) SetDlgItemTextW(window, 1004, selected);
    return TRUE;
  }
  if (command == 1 || command == 2) {
    if (command == 1 && context) {
      wchar_t target[MAX_PATH];
      GetDlgItemTextW(window, 1004, target, MAX_PATH);
      if (IsDlgButtonChecked(window, 1006) == BST_CHECKED) {
        wchar_t backup[MAX_PATH + 4];
        int i = 0;
        while (target[i] && i < MAX_PATH) {
          backup[i] = target[i];
          ++i;
        }
        backup[i] = '.';
        backup[i + 1] = 'b';
        backup[i + 2] = 'a';
        backup[i + 3] = 'k';
        backup[i + 4] = 0;
        CopyFileW(target, backup, FALSE);
      }
      wchar_t output[MAX_PATH + 8];
      int i = 0;
      while (target[i] && i < MAX_PATH) {
        output[i] = target[i];
        ++i;
      }
      const wchar_t suffix[] = L".xpatch-new";
      for (int j = 0; suffix[j]; ++j) output[i++] = suffix[j];
      output[i] = 0;
      if (RunApply(*context, target, output)) {
        if (MoveFileExW(output, target, MOVEFILE_REPLACE_EXISTING)) {
          MessageBoxW(window, L"Patch applied and verified.", L"xPatch", 0);
        } else {
          DeleteFileW(output);
          MessageBoxW(window, L"Close the target file and try again.", L"xPatch failed", 0x00000010);
        }
      } else {
        MessageBoxW(window, context->error, L"xPatch failed", 0x00000010);
      }
    }
    EndDialog(window, command == 1 ? 1 : 0);
    return TRUE;
  }
  return FALSE;
}

bool RunCli(Context& context, int argc, wchar_t** argv) {
  if (argc < 4) return false;
  return RunApply(context, argv[2], argv[3]);
}

void Startup() {
  Context& context = g_context;

  HMODULE module = GetModuleHandleW(0);
  HRSRC resource = FindResourceW(module, L"XPATCH_PAYLOAD", reinterpret_cast<LPCWSTR>(RT_RCDATA));
  if (!resource) {
    MessageBoxW(0, L"no patch payload found", L"xPatch", 0x10);
    ExitProcess(1);
  }
  HGLOBAL global = LoadResource(module, resource);
  const uint8_t* bytes = static_cast<const uint8_t*>(LockResource(global));
  const uint32_t size = SizeofResource(module, resource);
  if (!bytes || !LoadMetadata(context, bytes, size)) {
    MessageBoxW(0, L"bad patch payload", L"xPatch", 0x10);
    ExitProcess(1);
  }
  ResolveTarget(context);

  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc >= 2 && lstrcmpW(argv[1], L"--cli") == 0) {
    const bool ok = RunCli(context, argc, argv);
    ExitProcess(ok ? 0 : 1);
  }

  int length = 0;
  while (context.target[length] && length < MAX_PATH - 1) {
    context.targetPath[length] = context.target[length];
    ++length;
  }
  context.targetPath[length] = 0;

  unsigned int templateSize = 0;
  BuildDialog(g_template, &templateSize);
  DialogBoxIndirectParamW(module, reinterpret_cast<DLGTEMPLATE*>(g_template), 0, DialogProc,
                          reinterpret_cast<LPARAM>(&context));
  ExitProcess(0);
}

}  // namespace

extern "C" void WinMainCRTStartup() { Startup(); }

#endif
