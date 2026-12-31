#![no_std]

use core::panic::PanicInfo;

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {}
}

#[repr(C)]
pub struct LullabyIoState {
    pub sync_pending: u32,
    pub async_pending: u32,
    pub sync_ratio: u8,
    pub batch_count: u8,
    pub starved_async: u32,
}

#[repr(C)]
pub struct LullabyIoDecision {
    pub sync_quota: u32,
    pub async_quota: u32,
    pub next_starved_async: u32,
}

#[no_mangle]
pub extern "C" fn rust_lullaby_iosched_decide(st: LullabyIoState) -> LullabyIoDecision {
    if st.sync_pending == 0 && st.async_pending == 0 {
        return LullabyIoDecision {
            sync_quota: 0,
            async_quota: 0,
            next_starved_async: 0,
        };
    }

    if st.async_pending == 0 {
        let max_cap = (st.sync_ratio as u32).saturating_mul(st.batch_count as u32);
        return LullabyIoDecision {
            sync_quota: st.sync_pending.min(max_cap.max(1)),
            async_quota: 0,
            next_starved_async: 0,
        };
    }

    if st.sync_pending == 0 {
        return LullabyIoDecision {
            sync_quota: 0,
            async_quota: st.async_pending.min(st.batch_count as u32).max(1),
            next_starved_async: 0,
        };
    }

    let base_ratio = (st.sync_ratio as u32).max(1);
    let effective_ratio = if st.async_pending > 64 {
        (base_ratio / 2).max(4)
    } else {
        base_ratio
    };

    let sync_take = st.sync_pending.min(effective_ratio);
    let new_starved = st.starved_async.saturating_add(sync_take);

    let async_take = if new_starved >= effective_ratio {
        if st.async_pending > 128 { 4 } else { 1 }
    } else {
        0
    };

    let next_starved = if async_take > 0 { 0 } else { new_starved };

    LullabyIoDecision {
        sync_quota: sync_take.min(st.sync_pending),
        async_quota: async_take.min(st.async_pending),
        next_starved_async: next_starved,
    }
}
