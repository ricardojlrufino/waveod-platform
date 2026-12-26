// What a page built on this interface adds to it, set before main.ts runs. waveod Studio sets nothing.
import type { Component } from 'svelte';
import type { Backend } from './api';

export const ext: {
  /** what the page talks to, in place of the Python app and the demonstration */
  connect?: () => Promise<Backend>;
  /** the waiting screen's text and buttons while there is no pedal, in place of the USB ones */
  Connect?: Component<{ overlay: boolean }>;
  /** the 'vfx' screen */
  VfxScreen?: Component;
  /** waveod-desktop's own screen (its sound card and files) and its name in the bar */
  HostScreen?: Component;
  hostLabel?: () => string;
} = {};
