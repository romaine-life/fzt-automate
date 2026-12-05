//! Windows' processes and HID devices (Go: system_windows.go,
//! system_other.go).

#[cfg(not(windows))]
use crate::said::Cause;
#[cfg(not(windows))]
use crate::said::failf;

/// One HID interface's path and what it reports.
#[derive(Clone, Debug, Default)]
pub struct HidInterface {
    pub path: String,
    pub vendor: u16,
    pub product: u16,
    pub usage_page: u16,
    pub usage: u16,
}

#[cfg(not(windows))]
fn windows_only() -> Cause {
    failf("it works on Windows only")
}

#[cfg(not(windows))]
pub fn stop_processes(_image: &str) -> Result<(), Cause> {
    Err(windows_only())
}

#[cfg(not(windows))]
pub fn hid_interfaces() -> Result<Vec<HidInterface>, Cause> {
    Err(windows_only())
}

#[cfg(not(windows))]
pub fn write_hid(_path: &str, _reports: &[&[u8]]) -> Result<(), Cause> {
    Err(windows_only())
}

#[cfg(windows)]
mod win {
    use super::HidInterface;
    use crate::said::{Cause, detail, fail, failf};
    use windows_sys::Win32::Devices::DeviceAndDriverInstallation::{
        CM_GET_DEVICE_INTERFACE_LIST_PRESENT, CM_Get_Device_Interface_List_SizeW,
        CM_Get_Device_Interface_ListW, CR_SUCCESS,
    };
    use windows_sys::Win32::Devices::HumanInterfaceDevice::{
        HIDD_ATTRIBUTES, HIDP_CAPS, HidD_FreePreparsedData, HidD_GetAttributes, HidD_GetHidGuid,
        HidD_GetPreparsedData, HidP_GetCaps, PHIDP_PREPARSED_DATA,
    };
    use windows_sys::Win32::Foundation::{
        CloseHandle, GENERIC_READ, GENERIC_WRITE, INVALID_HANDLE_VALUE,
    };
    use windows_sys::Win32::Storage::FileSystem::{
        CreateFileW, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING, WriteFile,
    };
    use windows_sys::Win32::System::Diagnostics::ToolHelp::{
        CreateToolhelp32Snapshot, PROCESSENTRY32W, Process32FirstW, Process32NextW,
        TH32CS_SNAPPROCESS,
    };
    use windows_sys::Win32::System::Threading::{
        OpenProcess, PROCESS_SYNCHRONIZE, PROCESS_TERMINATE, TerminateProcess, WaitForSingleObject,
    };
    use windows_sys::core::GUID;

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain(Some(0)).collect()
    }

    /// Ends every process of this user's named image (fzt-picker.exe).
    pub fn stop_processes(image: &str) -> Result<(), Cause> {
        // SAFETY: the snapshot and process handles are opened and closed here.
        unsafe {
            let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if snap == INVALID_HANDLE_VALUE {
                return Err(fail(
                    "Windows couldn't list the running programs",
                    std::io::Error::last_os_error(),
                ));
            }
            let mut e: PROCESSENTRY32W = std::mem::zeroed();
            e.dwSize = std::mem::size_of::<PROCESSENTRY32W>() as u32;
            let mut ok = Process32FirstW(snap, &mut e);
            let me = std::process::id();
            let mut result = Ok(());
            while ok != 0 {
                let len = e
                    .szExeFile
                    .iter()
                    .position(|&c| c == 0)
                    .unwrap_or(e.szExeFile.len());
                let name = String::from_utf16_lossy(&e.szExeFile[..len]);
                if name.eq_ignore_ascii_case(image) && e.th32ProcessID != me {
                    let p =
                        OpenProcess(PROCESS_TERMINATE | PROCESS_SYNCHRONIZE, 0, e.th32ProcessID);
                    if p.is_null() {
                        let err = std::io::Error::last_os_error();
                        result = Err(fail(
                            format!(
                                "couldn't stop {}",
                                image.strip_suffix(".exe").unwrap_or(image)
                            ),
                            detail(format!("process {}: {err}", e.th32ProcessID)),
                        ));
                        break;
                    }
                    TerminateProcess(p, 1);
                    WaitForSingleObject(p, 5000);
                    CloseHandle(p);
                }
                ok = Process32NextW(snap, &mut e);
            }
            CloseHandle(snap);
            result
        }
    }

    pub fn hid_interfaces() -> Result<Vec<HidInterface>, Cause> {
        // SAFETY: buffers are sized by the calls that fill them; handles are closed here.
        unsafe {
            let mut guid: GUID = std::mem::zeroed();
            HidD_GetHidGuid(&mut guid);
            let mut len = 0u32;
            if CM_Get_Device_Interface_List_SizeW(
                &mut len,
                &guid,
                std::ptr::null(),
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT,
            ) != CR_SUCCESS
            {
                return Err(failf("Windows couldn't list the USB receivers"));
            }
            let mut buf = vec![0u16; len as usize];
            if CM_Get_Device_Interface_ListW(
                &guid,
                std::ptr::null(),
                buf.as_mut_ptr(),
                len,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT,
            ) != CR_SUCCESS
            {
                return Err(failf("Windows couldn't list the USB receivers"));
            }
            let mut out = Vec::new();
            for p in buf.split(|&c| c == 0).filter(|s| !s.is_empty()) {
                let path = String::from_utf16_lossy(p);
                let h = CreateFileW(
                    wide(&path).as_ptr(),
                    0,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    std::ptr::null(),
                    OPEN_EXISTING,
                    0,
                    std::ptr::null_mut(),
                );
                if h == INVALID_HANDLE_VALUE {
                    continue;
                }
                let mut info = HidInterface {
                    path,
                    ..Default::default()
                };
                let mut attrs: HIDD_ATTRIBUTES = std::mem::zeroed();
                attrs.Size = std::mem::size_of::<HIDD_ATTRIBUTES>() as u32;
                if HidD_GetAttributes(h, &mut attrs) {
                    info.vendor = attrs.VendorID;
                    info.product = attrs.ProductID;
                }
                let mut pre: PHIDP_PREPARSED_DATA = 0;
                if HidD_GetPreparsedData(h, &mut pre) {
                    let mut caps: HIDP_CAPS = std::mem::zeroed();
                    HidP_GetCaps(pre, &mut caps);
                    info.usage_page = caps.UsagePage;
                    info.usage = caps.Usage;
                    HidD_FreePreparsedData(pre);
                }
                CloseHandle(h);
                out.push(info);
            }
            Ok(out)
        }
    }

    /// Sends output reports to one HID interface.
    pub fn write_hid(path: &str, reports: &[&[u8]]) -> Result<(), Cause> {
        // SAFETY: the handle is opened and closed here; each write's buffer is a slice.
        unsafe {
            let h = CreateFileW(
                wide(path).as_ptr(),
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                std::ptr::null(),
                OPEN_EXISTING,
                0,
                std::ptr::null_mut(),
            );
            if h == INVALID_HANDLE_VALUE {
                return Err(std::io::Error::last_os_error().into());
            }
            let mut result = Ok(());
            for r in reports {
                let mut n = 0u32;
                if WriteFile(h, r.as_ptr(), r.len() as u32, &mut n, std::ptr::null_mut()) == 0 {
                    result = Err(std::io::Error::last_os_error().into());
                    break;
                }
                if n as usize != r.len() {
                    result = Err(failf("the receiver took only part of the setting"));
                    break;
                }
            }
            CloseHandle(h);
            result
        }
    }
}

#[cfg(windows)]
pub use win::{hid_interfaces, stop_processes, write_hid};
