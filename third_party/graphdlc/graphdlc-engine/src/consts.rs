pub const FLAG_IS_PATH_SOURCE: u8 = 1 << 0;
pub const FLAG_IS_ADDITIONAL_UPDATE: u8 = 1 << 1;
pub const FLAG_IS_BLOCKED: u8 = 1 << 2;
pub const FLAG_IS_BREAKPOINT: u8 = 0;
pub const FLAG_IS_UPDATED: u8 = 1 << 3;
pub const FLAG_IS_CHANGED: u8 = 1 << 4;
pub const FLAG_IS_READ_HEAD: u8 = 1 << 5;
pub const FLAG_IS_CYCLE_HEAD: u8 = 1 << 6;
pub const FLAG_IS_REQUEUE_TYPE: u8 = 1 << 7;

pub const NODE_TYPE_EMPTY: u8 = 0;
pub const NODE_TYPE_PATH: u8 = 1;
pub const NODE_TYPE_SOURCE: u8 = 2;
pub const NODE_TYPE_BLOCKER: u8 = 3;
pub const NODE_TYPE_DELAY: u8 = 4;
pub const NODE_TYPE_DETECTOR: u8 = 5;
pub const NODE_TYPE_IMPULSE: u8 = 6;
pub const NODE_TYPE_LOGIC_NOT: u8 = 7;
pub const NODE_TYPE_LOGIC_AND: u8 = 8;
pub const NODE_TYPE_LOGIC_XOR: u8 = 9;
pub const NODE_TYPE_LATCH: u8 = 10;
pub const NODE_TYPE_FLIP_FLOP: u8 = 11;
pub const NODE_TYPE_RANDOM: u8 = 12;
pub const NODE_TYPE_BUTTON: u8 = 13;
pub const NODE_TYPE_DIRECTIONAL_BUTTON: u8 = 14;

pub const NODE_SIGNAL_NONE: u8 = 0;
pub const NODE_SIGNAL_ACTIVE: u8 = 1;
pub const NODE_SIGNAL_PENDING: u8 = 2;
pub const NODE_SIGNAL_KEEP_SIGNAL: u8 = 3;

// Game Arrow Signals (Color Palette indices in Logic Arrows)
pub const ARROW_SIGNAL_NONE: u8 = 0;
pub const ARROW_SIGNAL_RED: u8 = 1;
pub const ARROW_SIGNAL_BLUE: u8 = 2;
pub const ARROW_SIGNAL_YELLOW: u8 = 3;
pub const ARROW_SIGNAL_GREEN: u8 = 4;
pub const ARROW_SIGNAL_ORANGE: u8 = 5;
pub const ARROW_SIGNAL_PURPLE: u8 = 6;
pub const ARROW_SIGNAL_BLACK: u8 = 7;

/// Maps game ArrowType (0..43) to its active signal color value
pub const ACTIVE_SIGNALS: [u8; 44] = {
    let mut table = [0u8; 44];
    table[0] = ARROW_SIGNAL_NONE; // EMPTY
    table[1] = ARROW_SIGNAL_RED; // ARROW
    table[2] = ARROW_SIGNAL_RED; // SOURCE
    table[3] = ARROW_SIGNAL_RED; // BLOCKER
    table[4] = ARROW_SIGNAL_RED; // DELAY
    table[5] = ARROW_SIGNAL_RED; // DETECTOR
    table[6] = ARROW_SIGNAL_RED; // SPLITTER_UP_DOWN
    table[7] = ARROW_SIGNAL_RED; // SPLITTER_UP_RIGHT
    table[8] = ARROW_SIGNAL_RED; // SPLITTER_UP_RIGHT_LEFT
    table[9] = ARROW_SIGNAL_RED; // IMPULSE
    table[10] = ARROW_SIGNAL_BLUE; // BLUE_ARROW
    table[11] = ARROW_SIGNAL_BLUE; // DIAGONAL_ARROW
    table[12] = ARROW_SIGNAL_BLUE; // SPLITTER_UP_UP
    table[13] = ARROW_SIGNAL_BLUE; // SPLITTER_RIGHT_UP
    table[14] = ARROW_SIGNAL_BLUE; // SPLITTER_UP_DIAGONAL
    table[15] = ARROW_SIGNAL_YELLOW; // LOGIC_NOT
    table[16] = ARROW_SIGNAL_YELLOW; // LOGIC_AND
    table[17] = ARROW_SIGNAL_YELLOW; // LOGIC_XOR
    table[18] = ARROW_SIGNAL_YELLOW; // LATCH
    table[19] = ARROW_SIGNAL_YELLOW; // FLIP_FLOP
    table[20] = ARROW_SIGNAL_ORANGE; // RANDOM
    table[21] = ARROW_SIGNAL_ORANGE; // BUTTON
    table[22] = ARROW_SIGNAL_RED; // LEVEL_SOURCE
    table[23] = ARROW_SIGNAL_RED; // LEVEL_TARGET
    table[24] = ARROW_SIGNAL_ORANGE; // DIRECTIONAL_BUTTON
    table[25] = ARROW_SIGNAL_NONE; // WALL
    table[26] = ARROW_SIGNAL_NONE; // QUESTION
                                   // Unified display/output/logger arrows (receive-only, purple active signal)
    table[29] = ARROW_SIGNAL_PURPLE; // MUSIC
    table[34] = ARROW_SIGNAL_PURPLE; // LOGGER
    table[42] = ARROW_SIGNAL_PURPLE; // LOGGER_VARIANT_42
    table[43] = ARROW_SIGNAL_PURPLE; // LOGGER_VARIANT_43
    table
};

pub const CYCLE_HEAD_TYPE_NONE: u8 = 0;
pub const CYCLE_HEAD_TYPE_READ: u8 = 1;
pub const CYCLE_HEAD_TYPE_WRITE: u8 = 2;
pub const CYCLE_HEAD_TYPE_CLEAR: u8 = 3;
pub const CYCLE_HEAD_TYPE_XOR_WRITE: u8 = 4;
pub const CYCLE_HEAD_FLAG_DEFER: u8 = 0x80;
pub const CYCLE_HEAD_TYPE_MASK: u8 = 0x7F;

pub const CHUNK_FLAG_IS_DIRTY: u8 = 1 << 0;
