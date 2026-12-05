//! The resident's standard output kept for its pipe to the sessions role,
//! and the process's own standard output and error pointed at nothing, so
//! nothing else can write into the pipe (Go: serveMain's os.Stdout and
//! os.Stderr swapped for os.DevNull).

use std::io::Write;

#[cfg(windows)]
pub fn take_stdout_for_pipe() -> Option<Box<dyn Write + Send>> {
    use std::os::windows::io::{AsHandle, IntoRawHandle};
    use windows_sys::Win32::System::Console::{STD_ERROR_HANDLE, STD_OUTPUT_HANDLE, SetStdHandle};
    let pipe = std::io::stdout().as_handle().try_clone_to_owned().ok()?;
    let pipe = std::fs::File::from(pipe);
    if let Ok(null) = std::fs::OpenOptions::new().write(true).open("NUL") {
        let raw = null.into_raw_handle();
        // SAFETY: the NUL handle is ours and stays open for the process's life.
        unsafe {
            SetStdHandle(STD_OUTPUT_HANDLE, raw as _);
            SetStdHandle(STD_ERROR_HANDLE, raw as _);
        }
    }
    Some(Box::new(pipe))
}

#[cfg(unix)]
pub fn take_stdout_for_pipe() -> Option<Box<dyn Write + Send>> {
    use std::os::fd::{AsRawFd, FromRawFd};
    // SAFETY: dup and dup2 on this process's own descriptors.
    unsafe {
        let fd = libc::dup(1);
        if fd < 0 {
            return None;
        }
        if let Ok(null) = std::fs::OpenOptions::new().write(true).open("/dev/null") {
            libc::dup2(null.as_raw_fd(), 1);
            libc::dup2(null.as_raw_fd(), 2);
        }
        Some(Box::new(std::fs::File::from_raw_fd(fd)))
    }
}
