import type { WASI } from '@tybys/wasm-util';

// Different browser workers have different origins for performance.now().
// Firmware tasks compare timestamps across workers, so use the same timeline
// for monotonic clocks in the browser and in every WASI worker.
export function sharedClockImports(wasi: WASI, memory: WebAssembly.Memory): WebAssembly.ModuleImports {
  const imports = wasi.wasiImport;
  return {
    ...imports,
    clock_time_get(id: number, precision: bigint, address: number): number {
      if (id !== 1 || address <= 0 || address + 8 > memory.buffer.byteLength) {
        return imports.clock_time_get(id, precision, address);
      }
      const timestamp = performance.timeOrigin + performance.now();
      const nanoseconds = BigInt(Math.floor(timestamp * 1000)) * 1000n;
      new DataView(memory.buffer).setBigUint64(address, nanoseconds, true);
      return 0;
    },
  };
}
