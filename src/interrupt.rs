//! Ctrl+C left to a program run on this terminal (Go: signal.Ignore and
//! signal.Reset of os.Interrupt): it reaches every program on the
//! terminal, and this one waits for the program instead of ending.

/// Ignores Ctrl+C while it lives.
pub struct Ignored;

impl Ignored {
    pub fn new() -> Ignored {
        #[cfg(windows)]
        // SAFETY: a null handler with TRUE makes this process ignore Ctrl+C.
        unsafe {
            windows_sys::Win32::System::Console::SetConsoleCtrlHandler(None, 1);
        }
        #[cfg(unix)]
        // SAFETY: SIG_IGN for SIGINT, put back on drop.
        unsafe {
            libc::signal(libc::SIGINT, libc::SIG_IGN);
        }
        Ignored
    }
}

impl Default for Ignored {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Ignored {
    fn drop(&mut self) {
        #[cfg(windows)]
        // SAFETY: undoes new's.
        unsafe {
            windows_sys::Win32::System::Console::SetConsoleCtrlHandler(None, 0);
        }
        #[cfg(unix)]
        // SAFETY: undoes new's.
        unsafe {
            libc::signal(libc::SIGINT, libc::SIG_DFL);
        }
    }
}
