// Audio handling on the phone. Plain functions, so that node can test them.
var STEPS = [
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
  73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449,
  494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272,
  2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493,
  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
];
var INDEX_CHANGES = [-1, -1, -1, -1, 2, 4, 6, 8];

function clamp(value, low, high) {
  return value < low ? low : value > high ? high : value;
}

// Applies one 4 bit code to the state {predictor, index}.
function step(state, code) {
  var size = STEPS[state.index];
  var change = size >> 3;
  if (code & 4) change += size;
  if (code & 2) change += size >> 1;
  if (code & 1) change += size >> 2;
  state.predictor = clamp(state.predictor + (code & 8 ? -change : change), -32768, 32767);
  state.index = clamp(state.index + INDEX_CHANGES[code & 7], 0, 88);
  return state.predictor;
}

// IMA ADPCM, low nibble first, one continuous stream starting from zero state.
function decodeAdpcm(bytes) {
  var state = { predictor: 0, index: 0 };
  var samples = new Int16Array(bytes.length * 2);
  for (var i = 0; i < bytes.length; i++) {
    samples[2 * i] = step(state, bytes[i] & 15);
    samples[2 * i + 1] = step(state, bytes[i] >> 4);
  }
  return samples;
}

function wav(samples, rate) {
  var bytes = new Uint8Array(44 + samples.length * 2);
  var view = new DataView(bytes.buffer);
  function text(offset, value) {
    for (var i = 0; i < value.length; i++) bytes[offset + i] = value.charCodeAt(i);
  }
  text(0, 'RIFF');
  view.setUint32(4, 36 + samples.length * 2, true);
  text(8, 'WAVEfmt ');
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true);
  view.setUint16(22, 1, true);
  view.setUint32(24, rate, true);
  view.setUint32(28, rate * 2, true);
  view.setUint16(32, 2, true);
  view.setUint16(34, 16, true);
  text(36, 'data');
  view.setUint32(40, samples.length * 2, true);
  for (var i = 0; i < samples.length; i++) view.setInt16(44 + 2 * i, samples[i], true);
  return bytes;
}

// CRC-32 (IEEE), the same as src/c/crc32.h.
function crc32(bytes) {
  var crc = -1;
  for (var i = 0; i < bytes.length; i++) {
    crc ^= bytes[i];
    for (var bit = 0; bit < 8; bit++) crc = (crc >>> 1) ^ (0xEDB88320 & -(crc & 1));
  }
  return (crc ^ -1) >>> 0;
}

module.exports = { crc32: crc32, decodeAdpcm: decodeAdpcm, wav: wav };
