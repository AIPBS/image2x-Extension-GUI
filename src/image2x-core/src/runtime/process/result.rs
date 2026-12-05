use super::ProcessResult;

impl ProcessResult {
    /// The core's verdict for a completed process.
    pub fn succeeded(&self) -> bool {
        self.started
            && self.finished
            && self.exit_code == Some(0)
            && !self.timed_out
            && self.output_valid
    }

    /// Serialize process details and the core's verdict for IPC.
    pub fn wire_value(&self) -> serde_json::Result<serde_json::Value> {
        let mut value = serde_json::to_value(self)?;
        value["succeeded"] = self.succeeded().into();
        Ok(value)
    }
}
