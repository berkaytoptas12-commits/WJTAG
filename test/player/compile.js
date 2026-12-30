// SPDX-License-Identifier: MIT
// usage: node compile.js <file.svf> <output> [stream]
//        node compile.js <file.stp|file.hex|file.elf|file.bit> <output>
//        node compile.js <file.bin> <output> [address]
//        node compile.js <file.bit|file.mcs> <output> <bridge.bit>   for the flash
const fs = require('fs');
const path = require('path');
const loader = require('../../main/web/loader.js');
(async () => {
  const [, , input, output, stream] = process.argv, src = new Uint8Array(fs.readFileSync(input));
  // Uneven pieces, to find mistakes at the borders.
  async function* chunks() { for (let i = 0, n = 1; i < src.length; i += n, n = n * 7 % 9973 + 1) yield src.subarray(i, i + n); }
  try {
    if (/\.svf$/i.test(input) && stream) {
      const parts = [loader.svfHeader()];
      for await (const p of loader.svfOperations(chunks(), src.length)) parts.push(p);
      fs.writeFileSync(output, Buffer.concat(parts));
    } else {
      const r = /\.svf$/i.test(input) ? await loader.compileSvf(chunks(), src.length, path.basename(input), 14 << 20)
        : stream && fs.existsSync(stream) || /\.mcs$/i.test(input) ? await loader.compileFlash(src, path.basename(input), async () => new Uint8Array(fs.readFileSync(stream)))
        : /\.bit$/i.test(input) ? loader.compileBit(src, path.basename(input))
        : /\.(hex|bin|elf|axf)$/i.test(input) ? loader.compileFirmware(src, path.basename(input), stream && Number(stream))
        : loader.compileStapl(src, path.basename(input));
      if (!r) { console.log('TOO LARGE'); process.exit(3); }
      fs.writeFileSync(output, r.data);
      console.log(JSON.stringify(r.info));
    }
  } catch (e) {
    if (!(e instanceof loader.FileError)) throw e;
    console.log('ERROR ' + e.message);
    process.exit(2);
  }
})();
