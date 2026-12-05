//! `fzt-automate` as its own program, for the repo's tests and `cargo run`;
//! in the world it is ordos's fzt-automate role (`fzt_automate::run`, and
//! `fzt_automate::run_as` for a built-in by its own name).

fn main() {
    std::process::exit(fzt_automate::main_argv(std::env::args_os().collect()))
}
