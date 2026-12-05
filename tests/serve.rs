//! The resident's frames end to end (Go: serve_test.go's shape): it says
//! it is up, opens a script's picker for an 'O' frame, draws it as 'D'
//! frames, takes keys as 'I' frames, and ends the menu with an 'X' frame
//! holding the exit code and the pick; a menu closed with 'C' ends as
//! cancelled (130).

use std::io::{self, Read, Write};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use fzt_automate::serve::{Server, serve_menu};

/// The sessions role's side of the pipe, fed a frame at a time.
struct Pipe {
    rx: Receiver<Vec<u8>>,
    buf: Vec<u8>,
}

impl Read for Pipe {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if self.buf.is_empty() {
            match self.rx.recv() {
                Ok(b) => self.buf = b,
                Err(_) => return Ok(0),
            }
        }
        let n = out.len().min(self.buf.len());
        out[..n].copy_from_slice(&self.buf[..n]);
        self.buf.drain(..n);
        Ok(n)
    }
}

#[derive(Clone, Default)]
struct Out(Arc<Mutex<Vec<u8>>>);

impl Write for Out {
    fn write(&mut self, b: &[u8]) -> io::Result<usize> {
        self.0.lock().unwrap().extend_from_slice(b);
        Ok(b.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

fn frame(kind: u8, id: u32, payload: &[u8]) -> Vec<u8> {
    let mut f = vec![kind];
    f.extend_from_slice(&id.to_le_bytes());
    f.extend_from_slice(&(payload.len() as u32).to_le_bytes());
    f.extend_from_slice(payload);
    f
}

fn open(cols: u32, rows: u32, args: &[&str], stdin: &str) -> Vec<u8> {
    let mut p = Vec::new();
    for v in [cols, rows, args.len() as u32] {
        p.extend_from_slice(&v.to_le_bytes());
    }
    for a in args {
        p.extend_from_slice(&(a.len() as u32).to_le_bytes());
        p.extend_from_slice(a.as_bytes());
    }
    p.extend_from_slice(&(stdin.len() as u32).to_le_bytes());
    p.extend_from_slice(stdin.as_bytes());
    p.extend_from_slice(&0u32.to_le_bytes());
    p
}

/// The frames written so far: kind, menu, payload.
fn frames(out: &Out) -> Vec<(u8, u32, Vec<u8>)> {
    let b = out.0.lock().unwrap().clone();
    let mut v = Vec::new();
    let mut i = 0;
    while i + 9 <= b.len() {
        let id = u32::from_le_bytes(b[i + 1..i + 5].try_into().unwrap());
        let n = u32::from_le_bytes(b[i + 5..i + 9].try_into().unwrap()) as usize;
        if i + 9 + n > b.len() {
            break;
        }
        v.push((b[i], id, b[i + 9..i + 9 + n].to_vec()));
        i += 9 + n;
    }
    v
}

fn wait_for_exit(out: &Out, id: u32) -> (u32, String) {
    let deadline = Instant::now() + Duration::from_secs(10);
    loop {
        if let Some((_, _, p)) = frames(out)
            .into_iter()
            .find(|(k, i, _)| *k == b'X' && *i == id)
        {
            return (
                u32::from_le_bytes(p[..4].try_into().unwrap()),
                String::from_utf8_lossy(&p[4..]).into_owned(),
            );
        }
        assert!(Instant::now() < deadline, "menu {id} never ended");
        std::thread::sleep(Duration::from_millis(20));
    }
}

fn start() -> (Sender<Vec<u8>>, Out) {
    // Failures are logged in a folder of the test's own, not the PC's menu folder.
    let dir = std::env::temp_dir().join(format!("fzta-serve-{}", std::process::id()));
    let _ = std::fs::create_dir_all(&dir);
    // SAFETY: every test sets the same value before its server starts.
    unsafe { std::env::set_var("FZT_CONFIG_DIR", &dir) };
    let (tx, rx) = channel();
    let out = Out::default();
    let server = Server::new(Box::new(out.clone()), serve_menu);
    std::thread::spawn(move || {
        server.serve(&mut Pipe {
            rx,
            buf: Vec::new(),
        })
    });
    (tx, out)
}

#[test]
fn a_picker_opens_draws_takes_a_key_and_exits_with_its_pick() {
    let (tx, out) = start();
    tx.send(frame(
        b'O',
        7,
        &open(
            60,
            12,
            &["pick", "--border"],
            "alpha\tfirst\nbeta\tsecond\n",
        ),
    ))
    .unwrap();
    // Down, then Enter.
    tx.send(frame(b'I', 7, b"\x1b[B")).unwrap();
    tx.send(frame(b'I', 7, b"\r")).unwrap();
    let (code, stdout) = wait_for_exit(&out, 7);
    assert_eq!((code, stdout.as_str()), (0, "beta\tsecond\n"));
    let f = frames(&out);
    assert_eq!(
        f[0],
        (b'U', 0, Vec::new()),
        "it says it is up before anything else"
    );
    assert!(
        f.iter()
            .any(|(k, id, p)| *k == b'D' && *id == 7 && !p.is_empty()),
        "it drew the menu"
    );
}

#[test]
fn a_closed_menu_ends_cancelled() {
    let (tx, out) = start();
    tx.send(frame(b'O', 3, &open(40, 10, &["pick"], "one\ntwo\n")))
        .unwrap();
    tx.send(frame(b'C', 3, b"")).unwrap();
    assert_eq!(wait_for_exit(&out, 3), (130, String::new()));
}

#[test]
fn a_menu_it_doesnt_draw_says_so() {
    let (tx, out) = start();
    tx.send(frame(b'O', 4, &open(40, 10, &["--nope"], "")))
        .unwrap();
    assert_eq!(wait_for_exit(&out, 4).0, 2);
}
