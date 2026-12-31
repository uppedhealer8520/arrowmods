use crate::world::{ChunkView, WorldSink, WorldSource};
use std::collections::HashMap;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct MockArrow {
    pub arrow_type: u8,
    pub rotation: u8,
    pub flipped: bool,
    pub signal: u8,
    pub extra: u16,
}

impl Default for MockArrow {
    fn default() -> Self {
        Self {
            arrow_type: 0,
            rotation: 0,
            flipped: false,
            signal: 0,
            extra: 0,
        }
    }
}

pub struct MockChunk {
    pub x: i32,
    pub y: i32,
    pub arrows: [MockArrow; 256],
    pub is_held: [bool; 256],
}

impl MockChunk {
    pub fn new(x: i32, y: i32) -> Self {
        Self {
            x,
            y,
            arrows: [MockArrow::default(); 256],
            is_held: [false; 256],
        }
    }
}

pub struct MockChunkView<'a> {
    pub chunk: &'a MockChunk,
}

impl<'a> ChunkView for MockChunkView<'a> {
    fn coords(&self) -> (i32, i32) {
        (self.chunk.x, self.chunk.y)
    }

    fn get_arrow(&self, local_idx: usize) -> (u8, u8, bool, u8, u16) {
        let a = self.chunk.arrows[local_idx];
        (a.arrow_type, a.rotation, a.flipped, a.signal, a.extra)
    }
}

pub struct MockWorld {
    pub chunks: HashMap<(i32, i32), MockChunk>,
    pub chunk_order: Vec<(i32, i32)>,
    pub dirty: bool,
    pub revision: u64,
    pub dirty_chunks: Vec<u32>,
}

impl MockWorld {
    pub fn new() -> Self {
        Self {
            chunks: HashMap::new(),
            chunk_order: Vec::new(),
            dirty: false,
            revision: 0,
            dirty_chunks: Vec::new(),
        }
    }

    pub fn add_chunk(&mut self, x: i32, y: i32) {
        if !self.chunks.contains_key(&(x, y)) {
            self.chunks.insert((x, y), MockChunk::new(x, y));
            self.chunk_order.push((x, y));
            self.revision += 1;
        }
    }

    pub fn set_arrow(
        &mut self,
        x: i32,
        y: i32,
        local_idx: usize,
        arrow_type: u8,
        rotation: u8,
        flipped: bool,
        signal: u8,
    ) {
        self.add_chunk(x, y);
        let chunk = self.chunks.get_mut(&(x, y)).unwrap();
        chunk.arrows[local_idx] = MockArrow {
            arrow_type,
            rotation,
            flipped,
            signal,
            extra: 0,
        };
        self.revision += 1;
        self.dirty = true;
    }

    pub fn set_held(&mut self, x: i32, y: i32, local_idx: usize, held: bool) {
        if let Some(chunk) = self.chunks.get_mut(&(x, y)) {
            chunk.is_held[local_idx] = held;
        }
    }

    pub fn click_button(&mut self, x: i32, y: i32, local_idx: usize) {
        if let Some(chunk) = self.chunks.get_mut(&(x, y)) {
            chunk.arrows[local_idx].signal = 5;
        }
    }
}

pub struct MockChunkRef {
    pub x: i32,
    pub y: i32,
    pub arrows: [MockArrow; 256],
}

impl ChunkView for MockChunkRef {
    fn coords(&self) -> (i32, i32) {
        (self.x, self.y)
    }

    fn get_arrow(&self, local_idx: usize) -> (u8, u8, bool, u8, u16) {
        let a = self.arrows[local_idx];
        (a.arrow_type, a.rotation, a.flipped, a.signal, a.extra)
    }
}

impl WorldSource for MockWorld {
    type Chunk = MockChunkRef;

    fn for_each_chunk<F: FnMut(Self::Chunk)>(&self, mut f: F) {
        for coord in &self.chunk_order {
            if let Some(chunk) = self.chunks.get(coord) {
                let view = MockChunkRef {
                    x: chunk.x,
                    y: chunk.y,
                    arrows: chunk.arrows,
                };
                f(view);
            }
        }
    }

    fn revision(&self) -> u64 {
        self.revision
    }

    fn is_dirty(&self) -> bool {
        self.dirty
    }

    fn clear_dirty(&self) {
        // Clear dirty
    }

    fn inspect_button(
        &self,
        chunk_idx: u32,
        local_idx: usize,
        arrow_type: u8,
        current_signal: u8,
    ) -> (bool, bool) {
        if (chunk_idx as usize) < self.chunk_order.len() {
            let coord = self.chunk_order[chunk_idx as usize];
            if let Some(chunk) = self.chunks.get(&coord) {
                let arrow = chunk.arrows[local_idx];
                if arrow_type == 21 {
                    let is_click = arrow.signal != 0 && current_signal == 0;
                    return (false, is_click);
                } else if arrow_type == 24 {
                    let is_held = chunk.is_held[local_idx];
                    let is_click = arrow.signal != 0 && current_signal == 0;
                    return (is_held, is_click);
                }
            }
        }
        (false, false)
    }
}

impl WorldSink for MockWorld {
    fn get_arrow_info(&self, chunk_idx: u32, local_idx: usize) -> (u8, u8, u16) {
        if (chunk_idx as usize) < self.chunk_order.len() {
            let coord = self.chunk_order[chunk_idx as usize];
            if let Some(chunk) = self.chunks.get(&coord) {
                let a = chunk.arrows[local_idx];
                return (a.arrow_type, a.signal, a.extra);
            }
        }
        (0, 0, 0)
    }

    fn set_arrow_signal(&mut self, chunk_idx: u32, local_idx: usize, signal: u8) {
        if (chunk_idx as usize) < self.chunk_order.len() {
            let coord = self.chunk_order[chunk_idx as usize];
            if let Some(chunk) = self.chunks.get_mut(&coord) {
                chunk.arrows[local_idx].signal = signal;
            }
        }
    }

    fn mark_chunk_dirty(&mut self, chunk_idx: u32) {
        if !self.dirty_chunks.contains(&chunk_idx) {
            self.dirty_chunks.push(chunk_idx);
        }
    }
}
