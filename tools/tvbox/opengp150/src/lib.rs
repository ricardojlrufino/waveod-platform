// SPDX-License-Identifier: GPL-3.0-only
//! The effects of OpenGP150 one at a time, for C (og.h). Each instance is an engine of theirs with a single block on.

use core::ffi::c_char;
use opengp150_core as og;
use og::dsp::DspEngine;

/// The categories offered: NAM and Amp Mix need captures uploaded.
const CATEGORIES: [(usize, &str); 11] = [
    (0, "PRE"), (1, "WAH"), (2, "DRIVE"), (4, "AMP"), (5, "GATE"), (6, "CAB"), (7, "EQ"), (8, "MOD"), (9, "DELAY"),
    (10, "REVERB"), (11, "VOL"),
];

/// (category, model, menu) of effect i
fn find(i: usize) -> Option<(usize, usize, &'static str)> {
    let mut left = i;
    for (cat, menu) in CATEGORIES {
        let n = og::model_count(cat);
        if left < n {
            return Some((cat, left, menu));
        }
        left -= n;
    }
    None
}

fn descs(cat: usize, model: usize) -> impl Iterator<Item = &'static og::BlockParamDesc> {
    let id = og::effect_id_for_model(cat, model);
    og::effect_param_descs(id, cat).iter().filter(|d| d.unit != og::ParamUnit::ModelIndex)
}

unsafe fn copy(s: &str, out: *mut c_char, room: usize) {
    if room == 0 {
        return;
    }
    let n = s.len().min(room - 1);
    unsafe {
        core::ptr::copy_nonoverlapping(s.as_ptr(), out.cast::<u8>(), n);
        *out.add(n) = 0;
    }
}

#[repr(C)]
pub struct Info {
    id: u32,
    menu: [c_char; 8],
    short_name: [c_char; 8],
    name: [c_char; 32],
    nparams: i32,
}

#[repr(C)]
pub struct Param {
    name: [c_char; 24],
    min: f32,
    max: f32,
    step: f32,
    def: f32,
    unit: i32,                  // 0 none, 1 %, 2 dB, 3 ms, 4 Hz
}

#[unsafe(no_mangle)]
pub extern "C" fn og_count() -> i32 {
    CATEGORIES.iter().map(|&(cat, _)| og::model_count(cat) as i32).sum()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn og_info(i: i32, out: *mut Info) -> i32 {
    let Some((cat, model, menu)) = find(i as usize) else { return -1 };
    let (short, name) = og::model_name(cat, model);
    unsafe {
        let o = &mut *out;
        o.id = og::effect_id_for_model(cat, model);
        copy(menu, o.menu.as_mut_ptr(), o.menu.len());
        copy(short, o.short_name.as_mut_ptr(), o.short_name.len());
        copy(name, o.name.as_mut_ptr(), o.name.len());
        o.nparams = descs(cat, model).count() as i32;
    }
    0
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn og_param(i: i32, k: i32, out: *mut Param) -> i32 {
    let Some((cat, model, _)) = find(i as usize) else { return -1 };
    let Some(d) = descs(cat, model).nth(k as usize) else { return -1 };
    // the defaults of the model, which the table of descriptors does not always carry
    let defs = og::default_params_for_effect(og::effect_id_for_model(cat, model), cat);
    unsafe {
        let o = &mut *out;
        copy(d.name, o.name.as_mut_ptr(), o.name.len());
        (o.min, o.max, o.step) = (d.min, d.max, d.step);
        o.def = defs[d.param_idx as usize];
        o.unit = match d.unit {
            og::ParamUnit::Percent => 1,
            og::ParamUnit::Db | og::ParamUnit::Dbu => 2,
            og::ParamUnit::Ms => 3,
            og::ParamUnit::Hz => 4,
            _ => 0,
        };
    }
    0
}

pub struct Instance {
    engine: Box<DspEngine>,
    cat: usize,
    model: usize,
}

#[unsafe(no_mangle)]
pub extern "C" fn og_new(i: i32) -> *mut Instance {
    let Some((cat, model, _)) = find(i as usize) else { return core::ptr::null_mut() };
    let mut engine = Box::new(DspEngine::new());
    for (s, slot) in engine.slots.iter_mut().enumerate() {
        engine.order[s] = s as u8;
        slot.enabled = false;
        slot.effect_id = og::EFFECT_ID_EMPTY;
    }
    let id = og::effect_id_for_model(cat, model);
    engine.slots[cat].effect_id = id;
    engine.slots[cat].enabled = true;
    engine.slots[cat].params = og::default_params_for_effect(id, cat);
    Box::into_raw(Box::new(Instance { engine, cat, model }))
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn og_free(h: *mut Instance) {
    if !h.is_null() {
        drop(unsafe { Box::from_raw(h) });
    }
}

/// Parameter k (og_param) of the instance, in its own units.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn og_set(h: *mut Instance, k: i32, value: f32) {
    let h = unsafe { &mut *h };
    if let Some(d) = descs(h.cat, h.model).nth(k as usize) {
        h.engine.slots[h.cat].params[d.param_idx as usize] = value.clamp(d.min, d.max);
    }
}

/// The tempo the time parameters on a note division follow.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn og_tempo(h: *mut Instance, bpm: i32) {
    unsafe { &mut *h }.engine.tempo_bpm = bpm.clamp(40, 250) as u16;
}

/// Interleaved stereo in place, any number of frames. Off: the signal passes (delays and reverbs keep their tails).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn og_process(h: *mut Instance, io: *mut f32, frames: i32, enabled: i32) {
    let h = unsafe { &mut *h };
    let io = unsafe { core::slice::from_raw_parts_mut(io, 2 * frames as usize) };
    h.engine.slots[h.cat].enabled = enabled != 0;
    for block in io.chunks_mut(2 * og::AUDIO_BLOCK_SAMPLES) {
        let (mut l, mut r) = ([0.0f32; og::AUDIO_BLOCK_SAMPLES], [0.0f32; og::AUDIO_BLOCK_SAMPLES]);
        let n = block.len() / 2;
        for i in 0..n {
            (l[i], r[i]) = (block[2 * i], block[2 * i + 1]);
        }
        h.engine.process_stereo_block(&mut l[..n], &mut r[..n]);
        for i in 0..n {
            (block[2 * i], block[2 * i + 1]) = (l[i], r[i]);
        }
    }
}
