pub trait ChunkView {
    fn coords(&self) -> (i32, i32);
    /// Returns (arrow_type, rotation, flipped, signal, extra)
    fn get_arrow(&self, local_idx: usize) -> (u8, u8, bool, u8, u16);
}

pub trait WorldSource {
    type Chunk: ChunkView;

    fn for_each_chunk<F: FnMut(Self::Chunk)>(&self, f: F);
    fn revision(&self) -> u64;
    fn is_dirty(&self) -> bool;
    fn clear_dirty(&self);

    /// Checks if a button at (chunk_idx, local_idx) is held / clicked.
    /// Returns (is_held, is_click).
    fn inspect_button(
        &self,
        chunk_idx: u32,
        local_idx: usize,
        arrow_type: u8,
        current_signal: u8,
    ) -> (bool, bool);
}

pub trait WorldSink {
    /// Returns (arrow_type, signal, extra)
    fn get_arrow_info(&self, chunk_idx: u32, local_idx: usize) -> (u8, u8, u16);
    fn set_arrow_signal(&mut self, chunk_idx: u32, local_idx: usize, signal: u8);
    fn mark_chunk_dirty(&mut self, chunk_idx: u32);

    fn sync_chunk_changes(&mut self, chunk_idx: u32, changes: &[(usize, u8)]) {
        for &(local_idx, current_signal) in changes {
            let (arrow_type, current_arrow_signal, extra) =
                self.get_arrow_info(chunk_idx, local_idx);
            let game_signal =
                crate::compiler::arrow_signal_for_state(arrow_type, extra, current_signal);
            if current_arrow_signal != game_signal {
                self.set_arrow_signal(chunk_idx, local_idx, game_signal);
            }
        }
        if !changes.is_empty() {
            self.mark_chunk_dirty(chunk_idx);
        }
    }
}
