// cece_estado.rs - 📌 el estado de una conversación (lo que el modelo ya leyó), de la tarjeta a un archivo y al revés, a trozos: sin tener
// nunca una copia entera en la RAM, que en estos equipos va justa.  Dentro de gmodel.rs (fast.patch).
use super::{palabras, GSession, GpuModel};
use std::io::{Read, Write};

impl GpuModel {
    /// Lo que ocupa lo leído hasta `pos`.
    pub fn pesa(&self, pos: usize) -> u64 {
        self.pieces(pos).iter().map(|p| p.2).sum()
    }

    pub fn se_guarda(&self) -> bool {
        self.cpu.cfg.mla.is_none()
    }

    pub fn escribe(&mut self, s: &GSession, w: &mut dyn Write) -> Result<(), String> {
        let cap = (palabras() * (self.dm.h + self.dm.ne) * 4) as u64;
        for (b, desde, n) in self.pieces(s.pos) {
            let mut en = 0;
            while en < n {
                let m = (n - en).min(cap);
                self.g.barrier();
                self.g.copy(b, desde + en, self.hout.1, 0, m);
                self.g.submit_wait()?;
                w.write_all(unsafe { std::slice::from_raw_parts(self.hout.2, m as usize) }).map_err(|e| e.to_string())?;
                en += m;
            }
        }
        Ok(())
    }

    pub fn lee_estado(&mut self, r: &mut dyn Read, pos: usize, h1: u32, h2: u32) -> Result<GSession, String> {
        let mut s = self.session()?;
        self.ensure_kv(pos)?;
        let mut b = vec![0u8; 8 << 20];
        for (dst, desde, n) in self.pieces(pos) {
            let mut en = 0u64;
            while en < n {
                let m = ((n - en) as usize).min(b.len());
                r.read_exact(&mut b[..m]).map_err(|e| e.to_string())?;
                self.g.upload(dst, desde + en, &b[..m])?;
                en += m as u64;
            }
        }
        self.g.barrier();
        self.g.submit_wait()?;
        (s.pos, s.h1, s.h2) = (pos, h1, h2);
        Ok(s)
    }

    pub fn ultimas(s: &GSession) -> (u32, u32) {
        (s.h1, s.h2)
    }
}
