#![no_std]

use core::panic::PanicInfo;

extern "C" {
    fn panic(fmt: *const u8, ...) -> !;
}

#[panic_handler]
fn rust_panic(_info: &PanicInfo) -> ! {
    unsafe {
        panic(b"cpufreq_columbina: rust_moon_decide panicked!\n\0".as_ptr());
    }
}

#[repr(C)]
pub struct MoonTunersInput {
    pub up_threshold: u32,
    pub down_differential: u32,
    pub io_is_busy: u8,
    pub columbina_mode: u8,
    pub sampling_down_factor: u32,
}

#[repr(C)]
pub struct MoonDecision {
    pub next_freq: u32,
    pub updated_load: u32,
    pub rate_mult: u32,
    pub action: u8,
}

#[no_mangle]
pub extern "C" fn rust_moon_decide(
    raw_load: u32,
    prev_load: u32,
    cur_freq: u32,
    min_freq: u32,
    max_freq: u32,
    tuners: MoonTunersInput,
) -> MoonDecision {
    let mut load = raw_load.min(100);
    let prev = prev_load.min(100);

    if tuners.io_is_busy != 0 {
        if load > 50 && cur_freq > (max_freq / 2) {
            load = 100;
        } else {
            load += 100u32.saturating_sub(load) / 2;
        }
    }

    if load <= prev.saturating_add(35) {
        load = (load * 3 + prev) / 4;
    }
    if load.abs_diff(prev) < 3 {
        load = prev;
    }

    let saved_load = load;

    if tuners.columbina_mode != 0 {
        load = 100;
    }

    if load > tuners.up_threshold {
        let rate_mult = if cur_freq < max_freq {
            tuners.sampling_down_factor
        } else {
            1
        };
        MoonDecision {
            next_freq: max_freq,
            updated_load: saved_load,
            rate_mult,
            action: 1,
        }
    } else {
        if load.saturating_add(tuners.down_differential) > tuners.up_threshold {
            return MoonDecision {
                next_freq: cur_freq,
                updated_load: saved_load,
                rate_mult: 1,
                action: 0,
            };
        }

        let range = max_freq.saturating_sub(min_freq) as u64;
        let mut freq_next = min_freq.saturating_add(((load as u64 * range) / 100) as u32);

        if freq_next < cur_freq {
            let max_drop = ((range * 20) / 100) as u32;
            if cur_freq.saturating_sub(freq_next) > max_drop {
                freq_next = cur_freq.saturating_sub(max_drop);
            }
        }

        MoonDecision {
            next_freq: freq_next,
            updated_load: saved_load,
            rate_mult: 1,
            action: 2,
        }
    }
}
