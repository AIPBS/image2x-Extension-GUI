//! Keep the finish helper and its descendants in the supervised process group.

use std::io;

#[repr(C)]
struct Filter {
    code: u16,
    jt: u8,
    jf: u8,
    value: u32,
}

#[repr(C)]
struct Program {
    len: u16,
    filters: *const Filter,
}

unsafe extern "C" {
    fn prctl(option: i32, ...) -> i32;
}

pub(crate) fn contain() -> io::Result<()> {
    let (architecture, setsid, setpgid, clone, unshare, setns) = match std::env::consts::ARCH {
        "x86_64" => (0xc000_003e, 112, 109, 56, 272, 308),
        "aarch64" => (0xc000_00b7, 157, 154, 220, 97, 268),
        "x86" => (0x4000_0003, 66, 57, 120, 310, 346),
        "arm" => (0x4000_0028, 66, 57, 120, 337, 375),
        "riscv64" => (0xc000_00f3, 157, 154, 220, 97, 268),
        _ => {
            return Err(io::Error::new(
                io::ErrorKind::Unsupported,
                "finish containment architecture is unsupported",
            ))
        }
    };
    let filters = [
        Filter {
            code: 0x20,
            jt: 0,
            jf: 0,
            value: 4,
        },
        Filter {
            code: 0x15,
            jt: 1,
            jf: 0,
            value: architecture,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x8000_0000,
        },
        Filter {
            code: 0x20,
            jt: 0,
            jf: 0,
            value: 0,
        },
        Filter {
            code: 0x54,
            jt: 0,
            jf: 0,
            value: !0x4000_0000,
        },
        Filter {
            code: 0x15,
            jt: 0,
            jf: 1,
            value: setsid,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x0005_0001,
        },
        Filter {
            code: 0x15,
            jt: 0,
            jf: 1,
            value: setpgid,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x0005_0001,
        },
        // Returning ENOSYS for clone3 permits normal libc fallback to clone;
        // the latter's namespace flags can be checked directly below.
        Filter {
            code: 0x15,
            jt: 0,
            jf: 1,
            value: 435,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x0005_0026,
        },
        Filter {
            code: 0x15,
            jt: 0,
            jf: 1,
            value: unshare,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x0005_0001,
        },
        Filter {
            code: 0x15,
            jt: 0,
            jf: 1,
            value: setns,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x0005_0001,
        },
        Filter {
            code: 0x15,
            jt: 0,
            jf: 3,
            value: clone,
        },
        Filter {
            code: 0x20,
            jt: 0,
            jf: 0,
            value: 16,
        },
        Filter {
            code: 0x45,
            jt: 0,
            jf: 1,
            value: 0x7e02_0000,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x0005_0001,
        },
        Filter {
            code: 0x06,
            jt: 0,
            jf: 0,
            value: 0x7fff_0000,
        },
    ];
    let program = Program {
        len: filters.len() as u16,
        filters: filters.as_ptr(),
    };
    // The inherited filter prevents forked helpers from leaving the group;
    // an architecture change is rejected rather than bypassing the policy.
    // SAFETY: prctl receives documented scalar arguments and a filter program
    // whose stack storage remains valid throughout the synchronous call.
    if unsafe { prctl(38, 1usize, 0usize, 0usize, 0usize) } != 0
        || unsafe { prctl(22, 2usize, &program as *const Program, 0usize, 0usize) } != 0
    {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}
