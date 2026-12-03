//! Owns the private refresh-token slot and the launcher-only account queries.
use mk8_manifest::{verify, Installation, Result};
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader},
    path::Path,
    process::{Child, Command, Stdio},
    sync::mpsc::{self, Receiver},
    time::{Duration, Instant},
};

struct Slot {
    name: String,
    #[cfg(windows)]
    owner: std::os::windows::io::OwnedHandle,
    #[cfg(target_os = "linux")]
    owner: std::fs::File,
}

impl Slot {
    #[cfg(windows)]
    fn create() -> Result<Self> {
        use std::os::windows::io::{FromRawHandle, OwnedHandle};
        use windows_sys::Win32::{
            Foundation::{GetLastError, ERROR_ALREADY_EXISTS, INVALID_HANDLE_VALUE},
            System::Memory::{CreateFileMappingW, PAGE_READWRITE},
        };
        let id = u128::from_le_bytes(mk8_transport::random());
        let name = format!(r"Local\MK8-Nextendo-{id:032x}");
        let wide: Vec<_> = name.encode_utf16().chain([0]).collect();
        let handle = unsafe {
            CreateFileMappingW(
                INVALID_HANDLE_VALUE,
                std::ptr::null(),
                PAGE_READWRITE,
                0,
                600,
                wide.as_ptr(),
            )
        };
        if handle.is_null() {
            return Err(std::io::Error::last_os_error().to_string());
        }
        let existed = unsafe { GetLastError() == ERROR_ALREADY_EXISTS };
        let owner = unsafe { OwnedHandle::from_raw_handle(handle) };
        if existed {
            return Err("Não foi possível criar a sessão privada do Nextendo.".into());
        }
        Ok(Self { name, owner })
    }

    #[cfg(target_os = "linux")]
    fn create() -> Result<Self> {
        use std::os::fd::FromRawFd;
        let fd = unsafe { libc::memfd_create(c"mk8-nextendo".as_ptr(), libc::MFD_CLOEXEC) };
        if fd < 0 {
            return Err(std::io::Error::last_os_error().to_string());
        }
        let owner = unsafe { std::fs::File::from_raw_fd(fd) };
        if unsafe { libc::fchmod(fd, 0o600) } != 0 {
            return Err(std::io::Error::last_os_error().to_string());
        }
        owner.set_len(600).map_err(|e| e.to_string())?;
        Ok(Self {
            name: format!("/proc/{}/fd/{fd}", std::process::id()),
            owner,
        })
    }

    #[cfg(windows)]
    fn has_account(&self) -> bool {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::System::Memory::{MapViewOfFile, UnmapViewOfFile, FILE_MAP_READ};
        let view = unsafe { MapViewOfFile(self.owner.as_raw_handle(), FILE_MAP_READ, 0, 0, 1) };
        if view.Value.is_null() {
            return false;
        }
        let present = unsafe { view.Value.cast::<u8>().read_volatile() != 0 };
        unsafe { UnmapViewOfFile(view) };
        present
    }

    #[cfg(target_os = "linux")]
    fn has_account(&self) -> bool {
        use std::os::unix::fs::FileExt;
        let mut byte = [0];
        self.owner.read_at(&mut byte, 0).is_ok() && byte[0] != 0
    }
}

struct Job {
    child: Child,
    result: Receiver<Option<Value>>,
    login: bool,
}

#[derive(Default)]
pub struct Session {
    slot: Option<Slot>,
    job: Option<Job>,
    account: Option<Value>,
    checked: Option<Instant>,
    login_failed: bool,
}

impl Session {
    pub fn name(&mut self) -> Result<Option<String>> {
        if self.slot.is_none() {
            self.slot = Some(Slot::create()?);
        }
        Ok(self.slot.as_ref().map(|slot| slot.name.clone()))
    }

    fn poll(&mut self) {
        let Some(job) = &mut self.job else { return };
        let Some(status) = job.child.try_wait().ok().flatten() else {
            return;
        };
        let output = match job.result.try_recv() {
            Ok(output) => output,
            Err(mpsc::TryRecvError::Empty) => return,
            Err(mpsc::TryRecvError::Disconnected) => None,
        };
        self.checked = Some(Instant::now());
        self.login_failed = job.login && (!status.success() || output.is_none());
        self.account = if status.success() { output } else { None };
        self.job = None;
    }

    pub fn busy(&mut self) -> bool {
        self.poll();
        self.job.is_some()
    }

    pub fn start(&mut self, install: &Installation, local: &Path, login: bool) -> Result<()> {
        if self.busy() {
            return Err("Aguarde a consulta ao Nextendo.".into());
        }
        if !install.nextendo_launcher_supported {
            return Err("Atualize a build para entrar no Nextendo pelo launcher.".into());
        }
        verify(&install.executable)?;
        let name = self.name()?.ok_or("Sessão privada indisponível.")?;
        let mut command = Command::new(&install.executable.path);
        command
            .arg(if login {
                "--nextendo-launcher-login"
            } else {
                "--nextendo-launcher-status"
            })
            .current_dir(local)
            .env("MK8_NEXTENDO_TEST", "1")
            .env("MK8_NEXTENDO_SESSION", name)
            .env_remove("RECOMP_NEXTENDO_API")
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::null());
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            command.creation_flags(0x08000000);
        }
        let mut child = command.spawn().map_err(|e| e.to_string())?;
        let pipe = child.stdout.take().expect("configured child pipe");
        let (send, result) = mpsc::channel();
        std::thread::spawn(move || {
            let data = BufReader::new(pipe)
                .lines()
                .map_while(std::result::Result::ok)
                .find_map(|line| {
                    let json = line.strip_prefix("MK8 Nextendo snapshot ")?;
                    serde_json::from_str(json).ok()
                });
            let _ = send.send(data);
        });
        self.login_failed = false;
        self.job = Some(Job {
            child,
            result,
            login,
        });
        Ok(())
    }

    pub fn snapshot(
        &mut self,
        install: Option<&Installation>,
        local: &Path,
        can_refresh: bool,
    ) -> Value {
        self.poll();
        let supported = install.is_some_and(|game| game.nextendo_launcher_supported);
        let signed_in = self.slot.as_ref().is_some_and(Slot::has_account);
        let needs_refresh = self
            .checked
            .is_none_or(|when| when.elapsed() >= Duration::from_secs(30));
        if install
            .filter(|_| {
                supported && signed_in && can_refresh && self.job.is_none() && needs_refresh
            })
            .is_some_and(|game| self.start(game, local, false).is_err())
        {
            self.checked = Some(Instant::now());
            self.account = None;
        }
        let account = self.account.as_ref().filter(|_| signed_in);
        json!({
            "supported": supported,
            "signed_in": signed_in,
            "signing_in": self.job.as_ref().is_some_and(|job| job.login),
            "login_failed": self.login_failed,
            "can_change": can_refresh,
            "username": account.and_then(|value| value["username"].as_str()).unwrap_or(""),
            "players": account.and_then(|value| value["players"].as_u64()),
            "rooms": account.and_then(|value| value["rooms"].as_array()),
            "stale": !can_refresh && needs_refresh && account.is_some()
        })
    }

    pub fn sign_out(&mut self) {
        if let Some(mut job) = self.job.take() {
            let _ = job.child.kill();
            let _ = job.child.wait();
        }
        self.slot = None;
        self.account = None;
        self.checked = None;
        self.login_failed = false;
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        self.sign_out();
    }
}
