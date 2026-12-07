//! This machine's sign-in to the menu service (Go: credential.go): a home
//! machine signs in with a token OpenBao signs for its device key. Human
//! credentials have a separate store and are never renewed by a machine key.

use fzt::state::State;

use crate::frontend::failure::{Cause, report, sign_in_failed};

/// A token for the menu service (Go: ReadAuthToken).
pub fn read_auth_token() -> Result<String, Cause> {
    authclient::home_token("fzt-frontend").map(|c| c.token)
}

/// The enrolled machine's name without network access (Go: SignedInEmail).
pub fn signed_in_email(_dir: &str) -> String {
    match authclient::read_registration() {
        Ok(r) if !r.name.is_empty() => format!("Machine: {}", r.name),
        _ => String::new(),
    }
}

/// The tree owner a token names (Go: SubFromToken).
pub fn sub_from_token(token: &str) -> Result<String, Cause> {
    let claims = authclient::parse_claims(token).map_err(Cause::from)?;
    claims.tree_owner().map_err(Cause::from)
}

/// The palette's `validate`: who this machine is and how long its token
/// lasts, in the title (Go: HandleValidate).
pub fn handle_validate(s: &mut State) {
    let token = match read_auth_token() {
        Ok(t) => t,
        Err(e) => {
            let err = sign_in_failed(e);
            s.set_title(&report("sign-in check", err.as_ref()), 2);
            return;
        }
    };
    let c = authclient::parse_claims(&token).unwrap_or_default();
    let now = gotime::Time::now().unix_nanos();
    let left = gotime::Duration(c.exp.saturating_mul(1_000_000_000).saturating_sub(now))
        .round(gotime::Duration(60 * 1_000_000_000));
    s.set_title(
        &format!("{} · machine · token good for {left}", c.device),
        1,
    );
}
