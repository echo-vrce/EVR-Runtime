//! RESTART NOW: start the app's own launch intent, then the caller ends the process, so the staged version boots without
//! the player having to find the app again. Framework classes only (this may run on a thread Java never saw).
//!
//! The new window must belong to the new process. Android makes it in the process that runs, once that one has paused the
//! old window; up to 0.11.1 this happened within 20 ms, the process ended 300 ms later, and the headset kept the VR focus
//! on the dead one: a black window at the side, and neither head nor hands tracked (2026-12-22). So the main thread is
//! held first (it can neither pause nor make a window) and the caller ends the process at once: Android is left with a
//! window that no process has, and starts a new one for it, as from the headset's menu.

use jni_sys::*;
use std::ffi::{c_void, CStr};
use std::ptr::null_mut;
use std::sync::atomic::{AtomicBool, AtomicPtr, Ordering};
use std::time::Duration;

static VM: AtomicPtr<c_void> = AtomicPtr::new(null_mut());

pub fn set_vm(vm: *mut c_void) {
    VM.store(vm, Ordering::Release);
}

const FLAG_ACTIVITY_NEW_TASK: jint = 0x1000_0000;
const FLAG_ACTIVITY_CLEAR_TASK: jint = 0x0000_8000;

struct Env(*mut JNIEnv);

macro_rules! call {
    ($e:expr, $f:ident $(, $a:expr)*) => {
        ((**$e.0).$f.ok_or(concat!(stringify!($f), " missing"))?)($e.0 $(, $a)*)
    };
}

impl Env {
    /// Err when the last call threw or gave null.
    unsafe fn check<T>(&self, v: *mut T, what: &'static str) -> Result<*mut T, &'static str> {
        if call!(self, ExceptionCheck) != JNI_FALSE {
            call!(self, ExceptionClear);
            return Err(what);
        }
        if v.is_null() {
            Err(what)
        } else {
            Ok(v)
        }
    }
    unsafe fn method(&self, c: jclass, n: &'static CStr, sig: &'static CStr) -> Result<jmethodID, &'static str> {
        self.check(call!(self, GetMethodID, c, n.as_ptr(), sig.as_ptr()), "method not found")
    }
    /// An object-returning call on `o`.
    unsafe fn obj(&self, o: jobject, n: &'static CStr, sig: &'static CStr, a: &[jvalue]) -> Result<jobject, &'static str> {
        let c = self.check(call!(self, GetObjectClass, o), "object class")?;
        let m = self.method(c, n, sig)?;
        self.check(call!(self, CallObjectMethodA, o, m, a.as_ptr()), n.to_str().unwrap_or("call"))
    }
}

unsafe fn launch() -> Result<(), &'static str> {
    let vm = VM.load(Ordering::Acquire) as *mut JavaVM;
    if vm.is_null() {
        return Err("no Java VM");
    }
    let mut e: *mut c_void = null_mut();
    let attach = (**vm).AttachCurrentThread.ok_or("no attach")?;
    if attach(vm, &mut e, null_mut()) != JNI_OK || e.is_null() {
        return Err("attach failed");
    }
    let e = Env(e as *mut JNIEnv);
    let at = e.check(call!(e, FindClass, c"android/app/ActivityThread".as_ptr()), "ActivityThread")?;
    let cur = e.check(
        call!(e, GetStaticMethodID, at, c"currentApplication".as_ptr(), c"()Landroid/app/Application;".as_ptr()),
        "currentApplication",
    )?;
    let app = e.check(call!(e, CallStaticObjectMethodA, at, cur, std::ptr::null()), "no application")?;
    let pm = e.obj(app, c"getPackageManager", c"()Landroid/content/pm/PackageManager;", &[])?;
    let pkg = e.obj(app, c"getPackageName", c"()Ljava/lang/String;", &[])?;
    let sig = c"(Ljava/lang/String;)Landroid/content/Intent;";
    let intent = e.obj(pm, c"getLaunchIntentForPackage", sig, &[jvalue { l: pkg }])?;
    let flags = jvalue { i: FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK };
    e.obj(intent, c"addFlags", c"(I)Landroid/content/Intent;", &[flags])?;
    let c = e.check(call!(e, GetObjectClass, app), "context class")?;
    let start = e.method(c, c"startActivity", c"(Landroid/content/Intent;)V")?;
    let args = [jvalue { l: intent }];
    call!(e, CallVoidMethodA, app, start, args.as_ptr());
    if call!(e, ExceptionCheck) != JNI_FALSE {
        call!(e, ExceptionClear);
        return Err("startActivity threw");
    }
    Ok(())
}

static HELD: AtomicBool = AtomicBool::new(false);

extern "C" fn hold(_: libc::c_int) {
    HELD.store(true, Ordering::Release);
    loop {
        unsafe { libc::pause() };
    }
}

/// Stops the process's main thread where it is, for good. False when it did not stop within 0.2 s, or is this one.
unsafe fn hold_main_thread() -> bool {
    let pid = libc::getpid();
    if libc::gettid() == pid {
        return false; // it is in here, so it can do nothing else either
    }
    let mut a: libc::sigaction = std::mem::zeroed();
    a.sa_sigaction = hold as extern "C" fn(libc::c_int) as usize;
    libc::sigemptyset(&mut a.sa_mask);
    if libc::sigaction(libc::SIGUSR2, &a, null_mut()) != 0 || libc::syscall(libc::SYS_tgkill, pid, pid, libc::SIGUSR2) != 0 {
        return false;
    }
    (0..100).any(|_| {
        std::thread::sleep(Duration::from_millis(2));
        HELD.load(Ordering::Acquire)
    })
}

/// Asks Android to open the app again; the caller then ends the process at once.
pub fn relaunch() -> Result<(), &'static str> {
    // With the main thread held the collector could wait for it for ever: the process ends whatever happens.
    std::thread::spawn(|| {
        std::thread::sleep(Duration::from_secs(3));
        unsafe { libc::_exit(0) }
    });
    unsafe {
        hold_main_thread();
        launch()
    }
}
