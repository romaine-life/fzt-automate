//! fzt-automate --serve: it stays running and the sessions role draws the
//! menus it asks for (Go: serve.go; FZTA-25). The sessions role starts it
//! once and talks to it over its standard input and output.
//!
//! Each message is a frame: a kind byte, the menu's number and the length of
//! what follows, both four bytes little-endian, then that many bytes. From
//! the sessions role: 'O' open (columns, rows, the arguments, what the menu
//! reads as standard input, then the caller's folder), 'I' input, 'R'
//! resize, 'C' close. From fzt-automate: 'U' up (once, before any menu),
//! 'D' draw (terminal output) and 'X' exit (the code, then what the menu
//! wrote to its standard output).

use std::collections::HashMap;
use std::io::{self, Read, Write};
use std::path::Path;
use std::sync::{Arc, Mutex};

use fzt::terminal::{Live, ServedInput, served};

use crate::menu::{MenuIo, parse_menu_args, popup_main};
use crate::said::{FAILURE_LOG_NAME, detail, fail, log_failure};

pub const SERVE_ARG: &str = "--serve";
/// Starts a script's picker: fzt's flags follow.
pub const PICK_ARG: &str = "pick";

const FRAME_OPEN: u8 = b'O';
const FRAME_INPUT: u8 = b'I';
const FRAME_RESIZE: u8 = b'R';
const FRAME_CLOSE: u8 = b'C';
const FRAME_DRAW: u8 = b'D';
const FRAME_EXIT: u8 = b'X';
const FRAME_UP: u8 = b'U';
const FRAME_HEADER: usize = 9;
const FRAME_MAX: u32 = 64 << 20;

/// Writes whole frames, one at a time, from any thread.
#[derive(Clone)]
pub struct FrameWriter(Arc<Mutex<Box<dyn Write + Send>>>);

impl FrameWriter {
    pub fn new(w: Box<dyn Write + Send>) -> FrameWriter {
        FrameWriter(Arc::new(Mutex::new(w)))
    }

    pub fn write(&self, kind: u8, id: u32, parts: &[&[u8]]) -> io::Result<()> {
        let n: usize = parts.iter().map(|p| p.len()).sum();
        let mut buf = Vec::with_capacity(FRAME_HEADER + n);
        buf.push(kind);
        buf.extend_from_slice(&id.to_le_bytes());
        buf.extend_from_slice(&(n as u32).to_le_bytes());
        for p in parts {
            buf.extend_from_slice(p);
        }
        let mut w = self.0.lock().unwrap();
        w.write_all(&buf)?;
        w.flush()
    }
}

/// One frame: its kind, menu and payload.
pub fn read_frame(r: &mut dyn Read) -> io::Result<(u8, u32, Vec<u8>)> {
    let mut h = [0u8; FRAME_HEADER];
    r.read_exact(&mut h)?;
    let n = u32::from_le_bytes(h[5..9].try_into().unwrap());
    if n > FRAME_MAX {
        return Err(io::Error::other(format!("a frame of {n} bytes")));
    }
    let mut payload = vec![0u8; n as usize];
    r.read_exact(&mut payload)?;
    Ok((
        h[0],
        u32::from_le_bytes(h[1..5].try_into().unwrap()),
        payload,
    ))
}

/// An 'O' frame's payload.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct OpenRequest {
    pub cols: u32,
    pub rows: u32,
    pub args: Vec<String>,
    pub stdin: Vec<u8>,
    /// The caller's folder, or empty.
    pub dir: String,
}

pub fn parse_open(mut p: &[u8]) -> Result<OpenRequest, String> {
    let cut = || "open frame cut short".to_string();
    let next = |p: &mut &[u8]| -> Result<u32, String> {
        if p.len() < 4 {
            return Err(cut());
        }
        let v = u32::from_le_bytes(p[..4].try_into().unwrap());
        *p = &p[4..];
        Ok(v)
    };
    let mut req = OpenRequest {
        cols: next(&mut p)?,
        rows: next(&mut p)?,
        ..Default::default()
    };
    let argc = next(&mut p)?;
    let field = |p: &mut &[u8]| -> Result<Vec<u8>, String> {
        let n = next(p)? as usize;
        if p.len() < n {
            return Err(cut());
        }
        let b = p[..n].to_vec();
        *p = &p[n..];
        Ok(b)
    };
    for _ in 0..argc {
        req.args
            .push(String::from_utf8_lossy(&field(&mut p)?).into_owned());
    }
    req.stdin = field(&mut p)?;
    if p.len() >= 4 {
        req.dir = String::from_utf8_lossy(&field(&mut p)?).into_owned();
    }
    Ok(req)
}

/// A menu's terminal output, sent to the sessions role as 'D' frames.
struct DrawFrames {
    id: u32,
    out: FrameWriter,
}

impl Write for DrawFrames {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        self.out.write(FRAME_DRAW, self.id, &[buf])?;
        Ok(buf.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

/// Each newline written to it as CR LF, for text a menu prints as errors
/// into its popup, where a bare LF only moves down a row.
struct Crlf(DrawFrames);

impl Write for Crlf {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        let mut v = Vec::with_capacity(buf.len());
        for &b in buf {
            if b == b'\n' {
                v.push(b'\r');
            }
            v.push(b);
        }
        self.0.write(&v)?;
        Ok(buf.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

/// A buffer shared with the thread that writes it.
#[derive(Clone, Default)]
struct Captured(Arc<Mutex<Vec<u8>>>);

impl Write for Captured {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        self.0.lock().unwrap().extend_from_slice(buf);
        Ok(buf.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

/// An open menu.
struct Session {
    input: ServedInput,
    live: Mutex<Option<Live>>,
    closed: Mutex<bool>,
}

impl Session {
    /// Given the menu once it is open; a close that came first closes it.
    fn opened(&self, live: &Live) {
        *self.live.lock().unwrap() = Some(live.clone());
        if *self.closed.lock().unwrap() {
            live.close();
        }
    }

    fn close(&self) {
        *self.closed.lock().unwrap() = true;
        if let Some(l) = self.live.lock().unwrap().as_ref() {
            l.close();
        }
        self.input.hang_up();
    }
}

/// Runs an opened menu: its exit code.
pub type RunFn = fn(&OpenRequest, MenuIo) -> i32;

/// Reads the sessions role's frames and runs a session for each menu.
pub struct Server {
    out: FrameWriter,
    run: RunFn,
    sessions: Arc<Mutex<HashMap<u32, Arc<Session>>>>,
}

impl Server {
    pub fn new(out: Box<dyn Write + Send>, run: RunFn) -> Server {
        Server {
            out: FrameWriter::new(out),
            run,
            sessions: Arc::default(),
        }
    }

    /// Says it serves ('U', once) and reads frames until the sessions role
    /// closes the pipe, then closes any menu still open.
    pub fn serve(&self, input: &mut dyn Read) -> io::Result<()> {
        self.out.write(FRAME_UP, 0, &[])?;
        loop {
            match read_frame(input) {
                Ok((kind, id, payload)) => self.handle(kind, id, payload),
                Err(e) => {
                    self.close_all();
                    if e.kind() == io::ErrorKind::UnexpectedEof {
                        return Ok(());
                    }
                    return Err(e);
                }
            }
        }
    }

    fn handle(&self, kind: u8, id: u32, payload: Vec<u8>) {
        if kind == FRAME_OPEN {
            self.open(id, &payload);
            return;
        }
        let Some(sess) = self.sessions.lock().unwrap().get(&id).cloned() else {
            return; // a menu that has ended; the sessions role hasn't seen its exit yet
        };
        match kind {
            FRAME_INPUT => sess.input.input(&payload),
            FRAME_RESIZE if payload.len() >= 8 => {
                let cols = u32::from_le_bytes(payload[..4].try_into().unwrap());
                let rows = u32::from_le_bytes(payload[4..8].try_into().unwrap());
                sess.input.resize(cols as isize, rows as isize);
            }
            FRAME_CLOSE => sess.close(),
            _ => {}
        }
    }

    fn open(&self, id: u32, payload: &[u8]) {
        let Ok(req) = parse_open(payload) else {
            let _ = self.out.write(FRAME_EXIT, id, &[&1u32.to_le_bytes()]);
            return;
        };
        let (screen, input) = served(
            req.cols as isize,
            req.rows as isize,
            Box::new(DrawFrames {
                id,
                out: self.out.clone(),
            }),
        );
        let sess = Arc::new(Session {
            input,
            live: Mutex::new(None),
            closed: Mutex::new(false),
        });
        self.sessions.lock().unwrap().insert(id, sess.clone());
        let (out, run, sessions) = (self.out.clone(), self.run, self.sessions.clone());
        std::thread::spawn(move || {
            let stdout = Captured::default();
            let opened_sess = sess.clone();
            let mio = MenuIo {
                stdin: Box::new(io::Cursor::new(req.stdin.clone())),
                stdout: Box::new(stdout.clone()),
                stderr: Box::new(Crlf(DrawFrames {
                    id,
                    out: out.clone(),
                })),
                screen: Some(screen),
                live: Some(Box::new(move |l: &Live| opened_sess.opened(l))),
                resident: true,
            };
            let code =
                match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| run(&req, mio))) {
                    Ok(c) => c,
                    Err(payload) => {
                        // A menu that panics is recorded before it ends the
                        // program, which the sessions role starts again.
                        let what = payload
                            .downcast_ref::<&str>()
                            .map(|s| s.to_string())
                            .or_else(|| payload.downcast_ref::<String>().cloned())
                            .unwrap_or_else(|| "a panic".into());
                        logline::Logger::open_file(
                            Path::new(&crate::config_dir()).join(FAILURE_LOG_NAME),
                        )
                        .error("panic", &[("error", &what)]);
                        std::process::exit(2);
                    }
                };
            sessions.lock().unwrap().remove(&id);
            let written = stdout.0.lock().unwrap().clone();
            let _ = out.write(FRAME_EXIT, id, &[&(code as u32).to_le_bytes(), &written]);
        });
    }

    fn close_all(&self) {
        let open: Vec<Arc<Session>> = self.sessions.lock().unwrap().values().cloned().collect();
        for s in open {
            s.close();
        }
    }
}

/// A menu the sessions role asked for: the popup menu, as --popup would,
/// or a script's picker, as fzt would.
pub fn serve_menu(req: &OpenRequest, mut mio: MenuIo) -> i32 {
    if req.args.first().map(String::as_str) == Some(PICK_ARG) {
        let io = fzt_terminal::picker::Io {
            stdin: Box::new(std::mem::replace(&mut mio.stdin, Box::new(io::empty()))),
            stdin_terminal: false,
            stdout: Box::new(std::mem::replace(&mut mio.stdout, Box::new(io::sink()))),
            stderr: Box::new(std::mem::replace(&mut mio.stderr, Box::new(io::sink()))),
            screen: mio.screen.take(),
            dir: req.dir.clone(),
        };
        return fzt_terminal::picker::main(&req.args[1..], io);
    }
    let o = parse_menu_args(&req.args);
    if !o.popup {
        let err = fail(
            "tmux asked the at menu for something it doesn't draw",
            detail(format!(
                "{SERVE_ARG} runs --popup or {PICK_ARG}, not {}",
                crate::go_quote_list(&req.args)
            )),
        );
        let _ = writeln!(
            mio.stderr,
            "{}",
            log_failure("", "menu", &req.dir, err.as_ref())
        );
        return 2;
    }
    let cfg_dir = crate::config_dir();
    if let Err(e) = std::fs::create_dir_all(&cfg_dir) {
        let err = fail(format!("the at menu couldn't make its folder {cfg_dir}"), e);
        let _ = writeln!(mio.stderr, "{}", crate::said::on_screen(err.as_ref()));
        return 1;
    }
    crate::handoff::sync_on_open(&cfg_dir);
    popup_main(&o, &cfg_dir, mio)
}

/// fzt-automate --serve. Its standard output is the sessions role's pipe,
/// which its standard error shares, so nothing else may write to either:
/// what the process itself would print goes nowhere.
pub fn serve_main() -> i32 {
    let Some(pipe) = crate::stdio::take_stdout_for_pipe() else {
        return 1;
    };
    crate::menu::add_scripts_to_path();
    let server = Server::new(pipe, serve_menu);
    match server.serve(&mut io::stdin().lock()) {
        Ok(()) => 0,
        Err(_) => 1,
    }
}
