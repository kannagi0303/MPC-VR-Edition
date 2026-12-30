//! Optional UTF-8 release contract beside the executable:
//! format=1
//! minimum=0.2.0
//! video=1
//! audio=5
//!
//! Video schema 1 is MPC-VR-MFG, audio schema 5 includes PlaybackV5 and
//! its routing keys. These are storage contracts, not renderer versions.
use std::{
    env,
    fs::File,
    io::{ErrorKind, Read},
};

const FILE: &str = "MPCControlCenter.compat";
const LIMIT: u64 = 4096;

// Invoke again immediately before saving, even if the page was already open.
pub fn check(page: usize) -> Result<(), String> {
    let path = env::current_exe()
        .map_err(|e| e.to_string())?
        .with_file_name(FILE);
    let contract = match File::open(path) {
        Err(e) if e.kind() == ErrorKind::NotFound => None,
        Err(e) => return Err(format!("Cannot open {FILE}: {e}")),
        Ok(file) => {
            let mut text = String::new();
            file.take(LIMIT + 1)
                .read_to_string(&mut text)
                .map_err(|e| format!("Cannot read {FILE}: {e}"))?;
            Some(text)
        }
    };
    check_candidate(page, contract.as_deref(), env!("CARGO_PKG_VERSION"))
}

// Only stable major.minor.patch builds are covered by format 1.
fn version(value: &str) -> Result<[u32; 3], String> {
    let mut parts = value.split('.');
    let mut triple = [0; 3];
    for n in &mut triple {
        let p = parts.next().unwrap_or_default();
        *n = p.parse().map_err(|_| "Invalid Control Center version")?;
        if p != n.to_string() {
            return Err("Invalid Control Center version".into());
        }
    }
    if parts.next().is_some() {
        return Err("Invalid Control Center version".into());
    }
    Ok(triple)
}

// A future updater can preflight each page against the proposed package.
// This checks compatibility alone. It does not authenticate update files.
pub fn check_candidate(page: usize, contract: Option<&str>, candidate: &str) -> Result<(), String> {
    let (key, schema) = match page {
        0 => ("video", "1"),
        1 => ("audio", "5"),
        _ => return Err("Unknown settings page".into()),
    };
    let Some(text) = contract else { return Ok(()) }; // Legacy distribution.
    if text.len() > LIMIT as usize {
        return Err(format!("{FILE} is too large"));
    }
    let mut fields = std::collections::BTreeMap::new();
    for line in text
        .trim_start_matches('\u{feff}')
        .lines()
        .map(str::trim)
        .filter(|s| !s.is_empty())
    {
        let (k, v) = line
            .split_once('=')
            .ok_or_else(|| format!("Invalid {FILE}"))?;
        if !matches!(k, "format" | "minimum" | "video" | "audio") || fields.insert(k, v).is_some() {
            return Err(format!("Unknown or duplicate field in {FILE}"));
        }
    }
    if fields.get("format") != Some(&"1") {
        return Err(format!("Unsupported {FILE} format"));
    }
    let minimum = fields
        .get("minimum")
        .ok_or_else(|| format!("Missing minimum in {FILE}"))?;
    if version(candidate)? < version(minimum)? {
        return Err(format!("Control Center {minimum} or later required"));
    }
    if fields.get(key) != Some(&schema) {
        return Err(format!(
            "Unsupported or missing {key} settings schema in {FILE}"
        ));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    const V1: &str = "format=1\nminimum=0.2.0\nvideo=1\naudio=5";

    #[test]
    fn legacy_and_upgrades() {
        assert!(check_candidate(0, None, "0.2.0").is_ok());
        assert!(check_candidate(0, Some(V1), "0.2.0").is_ok());
        assert!(check_candidate(1, Some(V1), "0.10.0").is_ok());
        assert!(check_candidate(0, Some(V1), "0.1.99").is_err());
        assert!(check_candidate(1, Some(V1), "0.2.0-rc1").is_err());
    }

    #[test]
    fn incompatible_page_is_isolated() {
        let future = V1.replace("audio=5", "audio=6");
        assert!(check_candidate(0, Some(&future), "0.2.0").is_ok());
        assert!(check_candidate(1, Some(&future), "0.2.0").is_err());
        for bad in [
            String::new(),
            V1.replace("format=1", "format=2"),
            format!("{V1}\nvideo=1"),
        ] {
            assert!(check_candidate(0, Some(&bad), "0.2.0").is_err());
        }
    }
}
