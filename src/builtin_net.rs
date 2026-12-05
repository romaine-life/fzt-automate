//! Built-ins that ask a service (Go: builtin_lights.go,
//! builtin_hubitat.go): the living room lights through home-hub, and
//! Hubitat's virtual devices.

use std::io::Write;
use std::time::Duration;

use serde_json::{Map, Value};

use crate::builtins::{Builtin, Ctx, usage_error};
use crate::said::{Cause, answered, detail, fail, sign_in_failed};

pub static LIGHTS: Builtin = Builtin {
    usage: "on | off [30|60|120] | night [warm|red|amber|blue] [minutes]",
    run: Some(run_lights),
    ..Builtin::new(
        "lights",
        "the living room lights: motion-controlled, held off for a while, or night mode",
    )
};

pub static HUBITAT_DEVICE: Builtin = Builtin {
    usage: "create <name> [type] [auto-off seconds] | update <id> <auto-off seconds>",
    run: Some(run_hubitat_device),
    ..Builtin::new(
        "hubitat-device",
        "create or change a Hubitat virtual device, through the LocalDeviceCreatorAPI app",
    )
};

const HOME_HUB_BASE: &str = "https://home-hub.home.romaine.life";
const NIGHT_COLORS: [&str; 4] = ["warm", "red", "amber", "blue"];

/// One try, bounded at `secs`, as Go's http.Client with a context deadline.
fn client(secs: u64) -> netclient::Client {
    let d = Duration::from_secs(secs);
    netclient::Client::new(netclient::Options {
        dial: d,
        headers: d,
        idle: d,
        no_retry: true,
        ..Default::default()
    })
}

/// Go's strconv.Atoi.
pub fn atoi(s: &str) -> Option<i64> {
    let digits = s.strip_prefix(['+', '-']).unwrap_or(s);
    if digits.is_empty() || !digits.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse::<i64>().ok()
}

fn run_lights(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    let (req, minutes_said) = lights_request(args)?;
    let room = set_living_room(&req).map_err(|e| fail("nothing was changed", e))?;
    let until = room.until.local().format("3:04 PM");
    Ok(match room.mode.as_str() {
        "night" => format!(
            "Night mode: {} for {minutes_said} min (until {until}). Motion turns the color bulbs on dim; everything else stays off.",
            room.color
        ),
        "held-off" => format!("Living room held off for {minutes_said} min (until {until})"),
        _ => "Living room lights ON (motion-controlled; timers reset)".into(),
    })
}

/// The request `lights` sends home-hub for its arguments, and the minutes it
/// names, or the usage error.
pub fn lights_request(args: &[String]) -> Result<(Map<String, Value>, i64), Cause> {
    if args.is_empty() {
        return Err(usage_error("lights"));
    }
    let mut req = Map::new();
    req.insert("mode".into(), Value::from(args[0].clone()));
    let mut minutes_said = 0i64;
    match args[0].as_str() {
        "on" => {
            if args.len() != 1 {
                return Err(usage_error("lights"));
            }
        }
        "off" => {
            let mut minutes = 30;
            if args.len() == 2 {
                minutes = atoi(&args[1]).unwrap_or(0);
            }
            if ![30, 60, 120].contains(&minutes) || args.len() > 2 {
                return Err(usage_error("lights"));
            }
            req.insert("minutes".into(), Value::from(minutes));
            minutes_said = minutes;
        }
        "night" => {
            let (mut color, mut minutes) = ("warm".to_string(), 120i64);
            let mut rest = &args[1..];
            if !rest.is_empty() && atoi(&rest[0]).is_none() {
                color = rest[0].clone();
                rest = &rest[1..];
            }
            if !rest.is_empty() {
                minutes = atoi(&rest[0]).unwrap_or(0);
                rest = &rest[1..];
            }
            if !NIGHT_COLORS.contains(&color.as_str())
                || !(1..=1440).contains(&minutes)
                || !rest.is_empty()
            {
                return Err(usage_error("lights"));
            }
            req.insert("color".into(), Value::from(color));
            req.insert("minutes".into(), Value::from(minutes));
            minutes_said = minutes;
        }
        _ => return Err(usage_error("lights")),
    }
    Ok((req, minutes_said))
}

/// home-hub's answer: the mode it's in now and until when.
struct LivingRoom {
    mode: String,
    until: gotime::Time,
    color: String,
}

fn set_living_room(req: &Map<String, Value>) -> Result<LivingRoom, Cause> {
    let credentials =
        authclient::home_token("home-hub").map_err(|e| sign_in_failed("home-hub", e))?;
    let body = serde_json::to_vec(req).unwrap_or_default();
    let r = netclient::Request::new("PUT", &format!("{HOME_HUB_BASE}/living-room"))
        .header("Authorization", &format!("Bearer {}", credentials.token))
        .header("Content-Type", "application/json")
        .body(body);
    let resp = client(20)
        .send(r)
        .map_err(|e| fail("can't reach home-hub", e))?;
    let status = resp.status();
    let text = resp.text().unwrap_or_default();
    let answer = &text.as_bytes()[..text.len().min(1 << 16)];
    if status != 200 {
        return Err(answered("home-hub", status, answer));
    }
    let v: Value =
        serde_json::from_slice(answer).map_err(|e| fail("home-hub's answer was unreadable", e))?;
    let field = |k: &str| v.get(k).and_then(Value::as_str).unwrap_or("").to_string();
    let until_text = field("until");
    let until = if until_text.is_empty() {
        gotime::Time::default()
    } else {
        gotime::parse(gotime::RFC3339, &until_text)
            .map_err(|e| fail("home-hub's answer was unreadable", detail(e.to_string())))?
    };
    Ok(LivingRoom {
        mode: field("mode"),
        until,
        color: field("color"),
    })
}

/// A JSON value as Go's %v prints what encoding/json decoded into `any`.
pub fn go_v(v: &Value) -> String {
    match v {
        Value::Null => "<nil>".into(),
        Value::String(s) => s.clone(),
        Value::Bool(b) => b.to_string(),
        Value::Number(n) => {
            let f = n.as_f64().unwrap_or(0.0);
            if f.fract() == 0.0 && f.abs() < 1e21 {
                format!("{}", f as i128)
            } else {
                format!("{f}")
            }
        }
        other => other.to_string(),
    }
}

fn run_hubitat_device(_: &Ctx, _: &mut dyn Write, args: &[String]) -> Result<String, Cause> {
    if args.len() < 2 {
        return Err(usage_error("hubitat-device"));
    }
    let mut payload = Map::new();
    let op = match args[0].as_str() {
        "create" => {
            if args.len() > 4 {
                return Err(usage_error("hubitat-device"));
            }
            payload.insert("deviceName".into(), Value::from(args[1].clone()));
            payload.insert(
                "deviceType".into(),
                Value::from(
                    args.get(2)
                        .cloned()
                        .unwrap_or_else(|| "Virtual Switch".into()),
                ),
            );
            if args.len() > 3 {
                match atoi(&args[3]) {
                    Some(n) if n > 0 => {
                        payload.insert("autoOffSeconds".into(), Value::from(n));
                    }
                    _ => return Err(usage_error("hubitat-device")),
                }
            }
            "createDevice"
        }
        "update" => {
            // From the menu, the id and seconds arrive as one typed argument.
            let joined = args[1..].join(" ");
            let f: Vec<&str> = joined.split_whitespace().collect();
            if f.len() != 2 {
                return Err(usage_error("hubitat-device"));
            }
            let id = atoi(f[0]).ok_or_else(|| usage_error("hubitat-device"))?;
            let n = match atoi(f[1]) {
                Some(n) if n > 0 => n,
                _ => return Err(usage_error("hubitat-device")),
            };
            payload.insert("deviceId".into(), Value::from(id));
            payload.insert("autoOffSeconds".into(), Value::from(n));
            "updateDevice"
        }
        _ => return Err(usage_error("hubitat-device")),
    };
    let path = std::path::Path::new(&std::env::var("USERPROFILE").unwrap_or_default())
        .join(".hubitat")
        .join("config.json");
    let shown = path.to_string_lossy().into_owned();
    let data =
        std::fs::read(&path).map_err(|e| fail(format!("no Hubitat config at {shown}"), e))?;
    let cfg: Value = serde_json::from_slice(&data)
        .map_err(|e| fail(format!("{shown} isn't a readable Hubitat config"), e))?;
    let text = |k: &str| cfg.get(k).and_then(Value::as_str).unwrap_or("").to_string();
    let app_id = go_v(cfg.get("creatorAppId").unwrap_or(&Value::Null));
    let url = format!(
        "http://{}/apps/api/{app_id}/{op}?access_token={}",
        text("hubIp"),
        text("creatorAccessToken")
    );
    let r = netclient::Request::post(
        &url,
        "application/json",
        serde_json::to_vec(&payload).unwrap_or_default(),
    );
    let resp = client(15)
        .send(r)
        .map_err(|e| fail("the hub didn't answer", e))?;
    let status = resp.status();
    let body = resp.text().unwrap_or_default();
    let result: Value = serde_json::from_str(&body).map_err(|e| {
        fail(
            "the hub didn't say whether it worked",
            detail(format!("HTTP {status} with no result: {e}")),
        )
    })?;
    if !result
        .get("success")
        .and_then(Value::as_bool)
        .unwrap_or(false)
    {
        let error = result.get("error").and_then(Value::as_str).unwrap_or("");
        return Err(fail("the hub turned it down", detail(error.to_string())));
    }
    let device = go_v(result.get("deviceId").unwrap_or(&Value::Null));
    if op == "createDevice" {
        return Ok(format!(
            "created {} as device {device}",
            gostrings::strconv::quote(&args[1])
        ));
    }
    Ok(format!("updated device {device}"))
}
