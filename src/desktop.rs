//! The desktop's windows and Start-menu programs, through Win32 and the
//! shell's COM interfaces (Go: desktop_windows.go, desktop_other.go), for
//! the windows and programs folders and launch.

use crate::said::{Cause, failf};

/// A window's handle.
pub type WindowHandle = usize;

/// One window the taskbar shows.
#[derive(Clone, Debug, Default)]
pub struct DesktopWindow {
    pub handle: WindowHandle,
    pub title: String,
    pub pid: u32,
    /// Empty when the process can't be opened (elevated, protected).
    pub process_path: String,
    /// The window's AppUserModelID, else its process's.
    pub app_id: String,
}

/// One program in the Start menu, as the shell's AppsFolder lists it.
#[derive(Clone, Debug, Default)]
pub struct StartApp {
    pub name: String,
    pub app_id: String,
}

pub fn windows_only() -> Cause {
    failf("this works on Windows only")
}

#[cfg(not(windows))]
mod imp {
    use super::*;
    pub fn list_windows() -> Result<Vec<DesktopWindow>, Cause> {
        Err(windows_only())
    }
    pub fn window_exists(_: WindowHandle) -> bool {
        false
    }
    pub fn focus_window(_: WindowHandle) -> bool {
        false
    }
    pub fn start_apps() -> Result<Vec<StartApp>, Cause> {
        Err(windows_only())
    }
    pub fn app_id_path(_: &str) -> String {
        String::new()
    }
    pub fn file_description(_: &str) -> String {
        String::new()
    }
    pub fn open_app(_: &str) -> Result<(), Cause> {
        Err(windows_only())
    }
    pub fn start_program(_: &str, _: &[String]) -> Result<(), Cause> {
        Err(windows_only())
    }
    pub fn final_path(path: &str) -> String {
        path.to_string()
    }
}

#[cfg(windows)]
#[allow(non_snake_case, clippy::upper_case_acronyms)]
mod imp {
    use super::*;
    use crate::said::{detail, fail};
    use std::ffi::c_void;
    use std::path::Path;
    use std::sync::Mutex;

    type HWND = isize;
    type HRESULT = i32;
    type BOOL = i32;
    type HANDLE = isize;

    #[repr(C)]
    #[derive(Clone, Copy, Default, PartialEq, Eq)]
    struct GUID {
        d1: u32,
        d2: u16,
        d3: u16,
        d4: [u8; 8],
    }

    const fn guid(d1: u32, d2: u16, d3: u16, d4: [u8; 8]) -> GUID {
        GUID { d1, d2, d3, d4 }
    }

    #[repr(C)]
    struct PropertyKey {
        fmtid: GUID,
        pid: u32,
    }

    #[repr(C)]
    struct PropVariant {
        vt: u16,
        reserved: [u16; 3],
        val: *mut c_void,
        val2: usize,
    }

    #[repr(C)]
    struct MouseInput {
        dx: i32,
        dy: i32,
        mouse_data: u32,
        flags: u32,
        time: u32,
        extra: usize,
    }

    #[repr(C)]
    struct Input {
        typ: u32,
        mouse: MouseInput,
    }

    #[link(name = "user32")]
    unsafe extern "system" {
        fn EnumWindows(cb: extern "system" fn(HWND, isize) -> BOOL, lparam: isize) -> BOOL;
        fn GetWindow(h: HWND, cmd: u32) -> HWND;
        fn GetWindowLongW(h: HWND, index: i32) -> i32;
        fn GetWindowTextW(h: HWND, buf: *mut u16, max: i32) -> i32;
        fn GetWindowTextLengthW(h: HWND) -> i32;
        fn IsIconic(h: HWND) -> BOOL;
        fn IsWindow(h: HWND) -> BOOL;
        fn IsWindowVisible(h: HWND) -> BOOL;
        fn ShowWindow(h: HWND, cmd: i32) -> BOOL;
        fn SetForegroundWindow(h: HWND) -> BOOL;
        fn SendInput(n: u32, inputs: *const Input, size: i32) -> u32;
        fn GetWindowThreadProcessId(h: HWND, pid: *mut u32) -> u32;
    }

    #[link(name = "dwmapi")]
    unsafe extern "system" {
        fn DwmGetWindowAttribute(h: HWND, attr: u32, out: *mut c_void, size: u32) -> HRESULT;
    }

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn OpenProcess(access: u32, inherit: BOOL, pid: u32) -> HANDLE;
        fn CloseHandle(h: HANDLE) -> BOOL;
        fn QueryFullProcessImageNameW(p: HANDLE, flags: u32, buf: *mut u16, size: *mut u32)
        -> BOOL;
        fn GetApplicationUserModelId(p: HANDLE, len: *mut u32, buf: *mut u16) -> i32;
        fn CreateFileW(
            name: *const u16,
            access: u32,
            share: u32,
            sa: *const c_void,
            disp: u32,
            flags: u32,
            tmpl: HANDLE,
        ) -> HANDLE;
        fn GetFinalPathNameByHandleW(h: HANDLE, buf: *mut u16, len: u32, flags: u32) -> u32;
    }

    #[link(name = "shell32")]
    unsafe extern "system" {
        fn SHGetPropertyStoreForWindow(h: HWND, iid: *const GUID, out: *mut *mut c_void)
        -> HRESULT;
        fn SHGetKnownFolderItem(
            id: *const GUID,
            flags: u32,
            token: HANDLE,
            iid: *const GUID,
            out: *mut *mut c_void,
        ) -> HRESULT;
        fn SHGetKnownFolderPath(
            id: *const GUID,
            flags: u32,
            token: HANDLE,
            out: *mut *mut u16,
        ) -> HRESULT;
    }

    #[link(name = "ole32")]
    unsafe extern "system" {
        fn CoInitializeEx(reserved: *const c_void, model: u32) -> HRESULT;
        fn CoUninitialize();
        fn CoCreateInstance(
            clsid: *const GUID,
            outer: *const c_void,
            ctx: u32,
            iid: *const GUID,
            out: *mut *mut c_void,
        ) -> HRESULT;
        fn CoTaskMemFree(p: *const c_void);
        fn PropVariantClear(v: *mut PropVariant) -> HRESULT;
        fn CLSIDFromString(s: *const u16, out: *mut GUID) -> HRESULT;
    }

    #[link(name = "version")]
    unsafe extern "system" {
        fn GetFileVersionInfoSizeW(name: *const u16, handle: *mut u32) -> u32;
        fn GetFileVersionInfoW(name: *const u16, handle: u32, len: u32, data: *mut c_void) -> BOOL;
        fn VerQueryValueW(
            block: *const c_void,
            sub: *const u16,
            out: *mut *mut c_void,
            len: *mut u32,
        ) -> BOOL;
    }

    const CLSCTX_ALL: u32 = 0x17;
    const GW_OWNER: u32 = 4;
    const GWL_EXSTYLE: i32 = -20;
    const WS_EX_TOOLWINDOW: u32 = 0x80;
    const WS_EX_NOACTIVATE: u32 = 0x0800_0000;
    const DWMWA_CLOAKED: u32 = 14;
    const DWM_CLOAKED_SHELL: u32 = 2;
    const SW_RESTORE: i32 = 9;
    const MOUSEEVENTF_MOVE: u32 = 1;
    const VT_LPWSTR: u16 = 31;
    const SIGDN_NORMALDISPLAY: usize = 0;
    const PROCESS_QUERY_LIMITED_INFORMATION: u32 = 0x1000;

    const IID_IPROPERTYSTORE: GUID = guid(
        0x886D8EEB,
        0x8CF2,
        0x4446,
        [0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99],
    );
    const CLSID_VIRTUAL_DESKTOP_MANAGER: GUID = guid(
        0xaa509086,
        0x5ca9,
        0x4c25,
        [0x8f, 0x95, 0x58, 0x9d, 0x3c, 0x07, 0xb4, 0x8a],
    );
    const IID_IVIRTUAL_DESKTOP_MANAGER: GUID = guid(
        0xa5cd92ff,
        0x29be,
        0x454c,
        [0x8d, 0x04, 0xd8, 0x28, 0x79, 0xfb, 0x3f, 0x1b],
    );
    const IID_ISHELLITEM: GUID = guid(
        0x43826d1e,
        0xe718,
        0x42ee,
        [0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe],
    );
    const IID_ISHELLITEM2: GUID = guid(
        0x7e9fb0d3,
        0x919f,
        0x4307,
        [0xab, 0x2e, 0x9b, 0x18, 0x60, 0x31, 0x0c, 0x93],
    );
    const IID_IENUMSHELLITEMS: GUID = guid(
        0x70629033,
        0xe363,
        0x4a28,
        [0xa5, 0x67, 0x0d, 0xb7, 0x80, 0x06, 0xe6, 0xd7],
    );
    const BHID_ENUM_ITEMS: GUID = guid(
        0x94f60519,
        0x2850,
        0x4924,
        [0xaa, 0x5a, 0xd1, 0x5e, 0x84, 0x86, 0x80, 0x39],
    );
    const FOLDERID_APPS_FOLDER: GUID = guid(
        0x1e87508d,
        0x89c2,
        0x42f0,
        [0x8a, 0x7e, 0x64, 0x5a, 0x0f, 0x50, 0xca, 0x58],
    );
    const PKEY_APP_USER_MODEL_ID: PropertyKey = PropertyKey {
        fmtid: guid(
            0x9F4C2855,
            0x9F79,
            0x4B39,
            [0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3],
        ),
        pid: 5,
    };

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(Some(0)).collect()
    }

    /// A NUL-terminated UTF-16 string.
    unsafe fn from_wide_ptr(p: *const u16) -> String {
        if p.is_null() {
            return String::new();
        }
        let mut n = 0;
        // SAFETY: the caller hands a NUL-terminated string.
        while unsafe { *p.add(n) } != 0 {
            n += 1;
        }
        String::from_utf16_lossy(unsafe { std::slice::from_raw_parts(p, n) })
    }

    fn from_wide(buf: &[u16]) -> String {
        let n = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
        String::from_utf16_lossy(&buf[..n])
    }

    /// Calls method `index` of a COM object's vtable with `args`.
    unsafe fn com_call(obj: *mut c_void, index: usize, args: &[usize]) -> HRESULT {
        // SAFETY: obj is a live COM object; its vtable holds the method at index.
        unsafe {
            let vtbl = *(obj as *const *const usize);
            let f = *vtbl.add(index);
            match args.len() {
                0 => {
                    std::mem::transmute::<usize, extern "system" fn(*mut c_void) -> HRESULT>(f)(obj)
                }
                1 => {
                    std::mem::transmute::<usize, extern "system" fn(*mut c_void, usize) -> HRESULT>(
                        f,
                    )(obj, args[0])
                }
                2 => std::mem::transmute::<
                    usize,
                    extern "system" fn(*mut c_void, usize, usize) -> HRESULT,
                >(f)(obj, args[0], args[1]),
                3 => std::mem::transmute::<
                    usize,
                    extern "system" fn(*mut c_void, usize, usize, usize) -> HRESULT,
                >(f)(obj, args[0], args[1], args[2]),
                4 => std::mem::transmute::<
                    usize,
                    extern "system" fn(*mut c_void, usize, usize, usize, usize) -> HRESULT,
                >(f)(obj, args[0], args[1], args[2], args[3]),
                _ => unreachable!("no COM call here takes more than four arguments"),
            }
        }
    }

    unsafe fn com_release(obj: *mut c_void) {
        // SAFETY: Release is method 2 of every COM object.
        unsafe {
            com_call(obj, 2, &[]);
        }
    }

    /// Runs `f` with COM started on this thread.
    fn with_com<T>(f: impl FnOnce() -> Result<T, Cause>) -> Result<T, Cause> {
        // SAFETY: paired with CoUninitialize below.
        let r = unsafe { CoInitializeEx(std::ptr::null(), 2) }; // apartment-threaded
        if r < 0 {
            return Err(fail(
                "Windows' shell couldn't start for this program",
                detail(format!("HRESULT {:#x}", r as u32)),
            ));
        }
        let out = f();
        // SAFETY: CoInitializeEx succeeded on this thread.
        unsafe { CoUninitialize() };
        out
    }

    static FOUND: Mutex<Vec<HWND>> = Mutex::new(Vec::new());

    extern "system" fn enum_cb(h: HWND, _: isize) -> BOOL {
        FOUND.lock().unwrap().push(h);
        1
    }

    /// The windows the taskbar would show, on every virtual desktop, in
    /// z-order: the most recently active first.
    pub fn list_windows() -> Result<Vec<DesktopWindow>, Cause> {
        with_com(|| unsafe {
            let mut vdm: *mut c_void = std::ptr::null_mut();
            if CoCreateInstance(
                &CLSID_VIRTUAL_DESKTOP_MANAGER,
                std::ptr::null(),
                CLSCTX_ALL,
                &IID_IVIRTUAL_DESKTOP_MANAGER,
                &mut vdm,
            ) != 0
            {
                vdm = std::ptr::null_mut(); // without it, a cloaked window counts as hidden
            }
            let handles = {
                let mut found = FOUND.lock().unwrap();
                found.clear();
                drop(found);
                let ok = EnumWindows(enum_cb, 0);
                let mut found = FOUND.lock().unwrap();
                let hs = std::mem::take(&mut *found);
                if ok == 0 {
                    if !vdm.is_null() {
                        com_release(vdm);
                    }
                    return Err(fail(
                        "Windows couldn't list the open windows",
                        std::io::Error::last_os_error(),
                    ));
                }
                hs
            };
            let out = handles
                .into_iter()
                .filter(|&h| is_taskbar_window(h, vdm))
                .map(describe_window)
                .collect();
            if !vdm.is_null() {
                com_release(vdm);
            }
            Ok(out)
        })
    }

    unsafe fn is_taskbar_window(h: HWND, vdm: *mut c_void) -> bool {
        unsafe {
            if IsWindowVisible(h) == 0 || GetWindow(h, GW_OWNER) != 0 {
                return false;
            }
            if (GetWindowLongW(h, GWL_EXSTYLE) as u32) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) != 0
            {
                return false;
            }
            if GetWindowTextLengthW(h) == 0 {
                return false;
            }
            let mut cloaked: u32 = 0;
            if DwmGetWindowAttribute(h, DWMWA_CLOAKED, &mut cloaked as *mut u32 as *mut c_void, 4)
                != 0
                || cloaked == 0
            {
                return true;
            }
            if cloaked != DWM_CLOAKED_SHELL || vdm.is_null() {
                return false;
            }
            let mut desktop = GUID::default();
            // IVirtualDesktopManager::GetWindowDesktopId is method 4.
            if com_call(vdm, 4, &[h as usize, &mut desktop as *mut GUID as usize]) != 0 {
                return false;
            }
            desktop != GUID::default()
        }
    }

    fn describe_window(h: HWND) -> DesktopWindow {
        let mut w = DesktopWindow {
            handle: h as usize,
            title: window_title(h),
            app_id: window_app_id(h),
            ..Default::default()
        };
        // SAFETY: the process handle is opened and closed here.
        unsafe {
            GetWindowThreadProcessId(h, &mut w.pid);
            let p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, w.pid);
            if p == 0 {
                return w;
            }
            let mut buf = vec![0u16; 1024];
            let mut size = buf.len() as u32;
            if QueryFullProcessImageNameW(p, 0, buf.as_mut_ptr(), &mut size) != 0 {
                w.process_path = String::from_utf16_lossy(&buf[..size as usize]);
            }
            if w.app_id.is_empty() {
                let mut id = vec![0u16; 256];
                let mut n = id.len() as u32;
                if GetApplicationUserModelId(p, &mut n, id.as_mut_ptr()) == 0 {
                    w.app_id = from_wide(&id);
                }
            }
            CloseHandle(p);
        }
        w
    }

    fn window_title(h: HWND) -> String {
        // SAFETY: the buffer is sized by the length Windows gives.
        unsafe {
            let n = GetWindowTextLengthW(h);
            let mut buf = vec![0u16; (n + 1).max(1) as usize];
            GetWindowTextW(h, buf.as_mut_ptr(), buf.len() as i32);
            from_wide(&buf)
        }
    }

    fn window_app_id(h: HWND) -> String {
        // SAFETY: the store and the variant are released here.
        unsafe {
            let mut store: *mut c_void = std::ptr::null_mut();
            if SHGetPropertyStoreForWindow(h, &IID_IPROPERTYSTORE, &mut store) != 0
                || store.is_null()
            {
                return String::new();
            }
            let mut v = PropVariant {
                vt: 0,
                reserved: [0; 3],
                val: std::ptr::null_mut(),
                val2: 0,
            };
            // IPropertyStore::GetValue is method 5.
            let r = com_call(
                store,
                5,
                &[
                    &PKEY_APP_USER_MODEL_ID as *const PropertyKey as usize,
                    &mut v as *mut PropVariant as usize,
                ],
            );
            let mut out = String::new();
            if r == 0 {
                if v.vt == VT_LPWSTR && !v.val.is_null() {
                    out = from_wide_ptr(v.val as *const u16);
                }
                PropVariantClear(&mut v);
            }
            com_release(store);
            out
        }
    }

    pub fn window_exists(h: WindowHandle) -> bool {
        // SAFETY: IsWindow takes any value.
        unsafe { IsWindow(h as HWND) != 0 }
    }

    /// Brings the window to the front, restoring it if minimized; a mouse
    /// move of zero gets past Windows' foreground lock.
    pub fn focus_window(h: WindowHandle) -> bool {
        let h = h as HWND;
        // SAFETY: plain window calls on a handle IsWindow vouched for.
        unsafe {
            if IsWindow(h) == 0 {
                return false;
            }
            if IsIconic(h) != 0 {
                ShowWindow(h, SW_RESTORE);
            }
            if SetForegroundWindow(h) != 0 {
                return true;
            }
            let input = Input {
                typ: 0,
                mouse: MouseInput {
                    dx: 0,
                    dy: 0,
                    mouse_data: 0,
                    flags: MOUSEEVENTF_MOVE,
                    time: 0,
                    extra: 0,
                },
            };
            SendInput(1, &input, std::mem::size_of::<Input>() as i32);
            SetForegroundWindow(h) != 0
        }
    }

    /// The shell's AppsFolder (what Get-StartApps reads).
    pub fn start_apps() -> Result<Vec<StartApp>, Cause> {
        with_com(|| unsafe {
            let mut folder: *mut c_void = std::ptr::null_mut();
            let r = SHGetKnownFolderItem(&FOLDERID_APPS_FOLDER, 0, 0, &IID_ISHELLITEM, &mut folder);
            if r != 0 {
                return Err(fail(
                    "Windows couldn't open the Start menu's apps",
                    detail(format!("opening the apps folder: HRESULT {:#x}", r as u32)),
                ));
            }
            let mut en: *mut c_void = std::ptr::null_mut();
            // IShellItem::BindToHandler is method 3.
            let r = com_call(
                folder,
                3,
                &[
                    0,
                    &BHID_ENUM_ITEMS as *const GUID as usize,
                    &IID_IENUMSHELLITEMS as *const GUID as usize,
                    &mut en as *mut *mut c_void as usize,
                ],
            );
            if r != 0 {
                com_release(folder);
                return Err(fail(
                    "Windows couldn't list the Start menu's apps",
                    detail(format!("HRESULT {:#x}", r as u32)),
                ));
            }
            let mut apps = Vec::new();
            loop {
                let mut item: *mut c_void = std::ptr::null_mut();
                let mut fetched: u32 = 0;
                // IEnumShellItems::Next is method 3; S_FALSE (1) at the end.
                if com_call(
                    en,
                    3,
                    &[
                        1,
                        &mut item as *mut *mut c_void as usize,
                        &mut fetched as *mut u32 as usize,
                    ],
                ) != 0
                    || fetched == 0
                {
                    break;
                }
                if let Some(app) = describe_app(item) {
                    apps.push(app);
                }
                com_release(item);
            }
            com_release(en);
            com_release(folder);
            Ok(apps)
        })
    }

    unsafe fn describe_app(item: *mut c_void) -> Option<StartApp> {
        unsafe {
            let mut name: *mut u16 = std::ptr::null_mut();
            // IShellItem::GetDisplayName is method 5.
            if com_call(
                item,
                5,
                &[SIGDN_NORMALDISPLAY, &mut name as *mut *mut u16 as usize],
            ) != 0
                || name.is_null()
            {
                return None;
            }
            let mut app = StartApp {
                name: from_wide_ptr(name),
                app_id: String::new(),
            };
            CoTaskMemFree(name as *const c_void);
            let mut item2: *mut c_void = std::ptr::null_mut();
            // IUnknown::QueryInterface is method 0.
            if com_call(
                item,
                0,
                &[
                    &IID_ISHELLITEM2 as *const GUID as usize,
                    &mut item2 as *mut *mut c_void as usize,
                ],
            ) != 0
            {
                return None;
            }
            let mut id: *mut u16 = std::ptr::null_mut();
            // IShellItem2::GetString is method 17.
            let r = com_call(
                item2,
                17,
                &[
                    &PKEY_APP_USER_MODEL_ID as *const PropertyKey as usize,
                    &mut id as *mut *mut u16 as usize,
                ],
            );
            com_release(item2);
            if r != 0 || id.is_null() {
                return None;
            }
            app.app_id = from_wide_ptr(id);
            CoTaskMemFree(id as *const c_void);
            Some(app)
        }
    }

    /// The program a Start-menu AppID names, when it names one: a desktop
    /// app's AppID is its path, or a known folder's id and the path under it.
    pub fn app_id_path(app_id: &str) -> String {
        if !app_id.to_lowercase().ends_with(".exe") {
            return String::new();
        }
        let b = app_id.as_bytes();
        if b.len() > 39 && b[0] == b'{' && b[37] == b'}' && b[38] == b'\\' {
            let mut g = GUID::default();
            // SAFETY: the out pointers are filled by Windows and freed here.
            unsafe {
                if CLSIDFromString(wide(&app_id[..38]).as_ptr(), &mut g) != 0 {
                    return String::new();
                }
                let mut p: *mut u16 = std::ptr::null_mut();
                if SHGetKnownFolderPath(&g, 0, 0, &mut p) != 0 {
                    return String::new();
                }
                let dir = from_wide_ptr(p);
                CoTaskMemFree(p as *const c_void);
                return gopath::join(&[&dir, &app_id[39..]]);
            }
        }
        if gopath::is_abs(app_id) {
            return app_id.to_string();
        }
        String::new()
    }

    /// A program's FileDescription version resource.
    pub fn file_description(path: &str) -> String {
        let name = wide(path);
        // SAFETY: the version block is sized by Windows; the pointers it hands
        // back point into it.
        unsafe {
            let size = GetFileVersionInfoSizeW(name.as_ptr(), std::ptr::null_mut());
            if size == 0 {
                return String::new();
            }
            let mut data = vec![0u8; size as usize];
            if GetFileVersionInfoW(name.as_ptr(), 0, size, data.as_mut_ptr() as *mut c_void) == 0 {
                return String::new();
            }
            let mut langs: *mut c_void = std::ptr::null_mut();
            let mut n = 0u32;
            if VerQueryValueW(
                data.as_ptr() as *const c_void,
                wide(r"\VarFileInfo\Translation").as_ptr(),
                &mut langs,
                &mut n,
            ) == 0
                || n < 4
            {
                return String::new();
            }
            let l = langs as *const u16;
            let key = format!(
                r"\StringFileInfo\{:04x}{:04x}\FileDescription",
                *l,
                *l.add(1)
            );
            let mut text: *mut c_void = std::ptr::null_mut();
            if VerQueryValueW(
                data.as_ptr() as *const c_void,
                wide(&key).as_ptr(),
                &mut text,
                &mut n,
            ) == 0
                || n == 0
            {
                return String::new();
            }
            from_wide_ptr(text as *const u16)
        }
    }

    /// Starts a program with its arguments, or opens a link, without
    /// waiting: handed to Windows, in the program's own folder.
    pub fn start_program(program: &str, args: &[String]) -> Result<(), Cause> {
        let dir = if gopath::is_abs(program) {
            gopath::dir(program)
        } else {
            String::new()
        };
        crate::handoff::open_outside(program, args, &dir)
    }

    /// The path Windows reports for a running program's file: folder links
    /// followed. Anything that can't be read stays as given.
    pub fn final_path(path: &str) -> String {
        if !gopath::is_abs(path) {
            return path.to_string();
        }
        // SAFETY: the handle is opened and closed here; the buffer is sized.
        unsafe {
            let h = CreateFileW(
                wide(path).as_ptr(),
                0,
                7,
                std::ptr::null(),
                3,
                0x0200_0000,
                0,
            );
            if h == -1 {
                return path.to_string();
            }
            let mut buf = vec![0u16; 32768];
            let n = GetFinalPathNameByHandleW(h, buf.as_mut_ptr(), buf.len() as u32, 0);
            CloseHandle(h);
            if n == 0 || n as usize > buf.len() {
                return path.to_string();
            }
            let fin = String::from_utf16_lossy(&buf[..n as usize]);
            if let Some(rest) = fin.strip_prefix(r"\\?\UNC\") {
                return format!(r"\\{rest}");
            }
            fin.strip_prefix(r"\\?\").unwrap_or(&fin).to_string()
        }
    }

    /// Starts an app from Windows' installed-apps list by its AppID.
    pub fn open_app(app_id: &str) -> Result<(), Cause> {
        crate::handoff::open_outside(&format!(r"shell:AppsFolder\{app_id}"), &[], "")
    }

    #[allow(dead_code)]
    fn _unused(_: &Path) {}
}

pub use imp::*;
