fn main() {
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        compile_version_resource();
    }
    let base = "../AudioRenderer/Source/Calibration";
    for name in [
        "AudioControlCodec.cpp",
        "AudioControlSettings.h",
        "SpeakerLayout.h",
        "PlacementLimits.h",
        "OffAxisEq.h",
        "DriverResponse.h",
        "PeakingSection.h",
    ] {
        println!("cargo:rerun-if-changed={base}/{name}");
    }
    cc::Build::new()
        .cpp(true)
        .std("c++17")
        .file(format!("{base}/AudioControlCodec.cpp"))
        .compile("mpc_audio_settings");
}

fn compile_version_resource() {
    use std::{env, fs, path::PathBuf};
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let rc = out.join("version.rc");
    let res = out.join("version.res");
    let template = "../build-support/edition-version.rcinc";
    println!("cargo:rerun-if-changed={template}");
    let version = env!("CARGO_PKG_VERSION");
    let numbers = version.replace('.', ",");
    fs::write(
        &rc,
        format!(
            r#"#define EDITION_VERSION "{version}"
#define EDITION_VERSION_NUM {numbers},0
#define EDITION_NAME "MPC Control Center"
#define EDITION_FILE "MPCControlCenter.exe"
#define EDITION_TYPE 1
{}"#,
            fs::read_to_string(template).unwrap()
        ),
    )
    .unwrap();
    let target = env::var("TARGET").unwrap();
    let mut compiler = std::process::Command::new("rc.exe");
    if let Some(tool) = cc::windows_registry::find_tool(&target, "cl.exe") {
        for (key, value) in tool.get_envs() {
            if key.eq_ignore_ascii_case(std::ffi::OsStr::new("PATH")) {
                if let Some(path) = env::split_paths(value)
                    .map(|p| p.join("rc.exe"))
                    .find(|p| p.is_file())
                {
                    compiler = std::process::Command::new(path);
                }
            }
        }
    }
    let status = compiler
        .arg("/nologo")
        .arg("/fo")
        .arg(&res)
        .arg(rc)
        .status()
        .expect("Windows SDK rc.exe is required");
    assert!(
        status.success(),
        "Failed to compile Control Center version resource"
    );
    println!(
        "cargo:rustc-link-arg-bin=MPCControlCenter={}",
        res.display()
    );
}
