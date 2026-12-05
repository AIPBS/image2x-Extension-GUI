//! Windows job ownership for process trees and their output pipes.

use std::ffi::c_void;
use std::io;
use std::os::windows::io::AsRawHandle;
use std::os::windows::process::CommandExt;
use std::process::{Child, Command};
use std::ptr;

type Handle = *mut c_void;

#[repr(C)]
#[derive(Default)]
struct BasicLimits {
    per_process_time: i64,
    per_job_time: i64,
    flags: u32,
    minimum_working_set: usize,
    maximum_working_set: usize,
    active_process_limit: u32,
    affinity: usize,
    priority_class: u32,
    scheduling_class: u32,
}

#[repr(C)]
#[derive(Default)]
struct IoCounters {
    read_operations: u64,
    write_operations: u64,
    other_operations: u64,
    read_bytes: u64,
    write_bytes: u64,
    other_bytes: u64,
}

#[repr(C)]
#[derive(Default)]
struct ExtendedLimits {
    basic: BasicLimits,
    io: IoCounters,
    process_memory_limit: usize,
    job_memory_limit: usize,
    peak_process_memory: usize,
    peak_job_memory: usize,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateJobObjectW(attributes: *mut c_void, name: *const u16) -> Handle;
    fn SetInformationJobObject(
        job: Handle,
        class: i32,
        information: *const c_void,
        length: u32,
    ) -> i32;
    fn AssignProcessToJobObject(job: Handle, process: Handle) -> i32;
    fn TerminateJobObject(job: Handle, exit_code: u32) -> i32;
    fn CloseHandle(handle: Handle) -> i32;
}

#[link(name = "ntdll")]
unsafe extern "system" {
    fn NtResumeProcess(process: Handle) -> i32;
    fn RtlNtStatusToDosError(status: i32) -> u32;
}

pub(crate) struct Job(Handle);

impl Job {
    fn new() -> io::Result<Self> {
        // SAFETY: null attributes/name request a new unnamed, non-inheritable job.
        let handle = unsafe { CreateJobObjectW(ptr::null_mut(), ptr::null()) };
        if handle.is_null() {
            return Err(io::Error::last_os_error());
        }
        let job = Self(handle);
        let mut limits = ExtendedLimits::default();
        limits.basic.flags = 0x2000; // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
                                     // SAFETY: limits has the documented extended-information layout and
                                     // remains alive for the duration of the call.
        if unsafe {
            SetInformationJobObject(
                job.0,
                9,
                &limits as *const _ as *const c_void,
                std::mem::size_of::<ExtendedLimits>() as u32,
            )
        } == 0
        {
            return Err(io::Error::last_os_error());
        }
        Ok(job)
    }

    pub(crate) fn terminate(&self) -> io::Result<()> {
        // SAFETY: this guard retains the live job handle until drop.
        if unsafe { TerminateJobObject(self.0, 1) } == 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(())
        }
    }
}

impl Drop for Job {
    fn drop(&mut self) {
        // Closing the final job handle kills descendants before pipe readers
        // and temporary output owners are released, even if the core exits.
        // SAFETY: this guard uniquely owns the job handle.
        unsafe {
            CloseHandle(self.0);
        }
    }
}

pub(crate) fn spawn(command: &mut Command) -> io::Result<(Child, Job)> {
    let job = Job::new()?;
    // Suspend before assigning the job: otherwise a fast child could spawn a
    // descendant before containment is established. No shell is involved.
    command.creation_flags(0x0000_0004 | 0x0000_0200 | 0x0800_0000);
    let mut child = command.spawn()?;
    // SAFETY: the child owns a valid process handle and remains suspended.
    if unsafe { AssignProcessToJobObject(job.0, child.as_raw_handle()) } == 0 {
        let error = io::Error::last_os_error();
        let _ = child.kill();
        let _ = child.wait();
        return Err(error);
    }
    // SAFETY: the process is still suspended and the handle remains live.
    let status = unsafe { NtResumeProcess(child.as_raw_handle()) };
    if status < 0 {
        // SAFETY: conversion accepts an NTSTATUS integer, not a pointer.
        let code = unsafe { RtlNtStatusToDosError(status) };
        let _ = job.terminate();
        let _ = child.wait();
        return Err(io::Error::from_raw_os_error(code as i32));
    }
    Ok((child, job))
}
