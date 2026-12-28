// cece_copia.rs - ✍ escribir varias palabras de golpe sin un modelo borrador (lo añade cmake/localmaxxer.cmake al motor de LocalMaxxer).
//
// Al corregir un programa, resumir o citar, lo siguiente casi siempre está ya escrito en la conversación.  Aquí se busca dónde aparecieron
// antes las últimas fichas y se le proponen al modelo las que venían detrás: las comprueba todas en una sola pasada y se queda las que
// habría escrito él (el texto es el mismo que sin esto).  LocalMaxxer solo lo hace con su borrador y al llamar a herramientas.
//
// Cada pasada con propuestas cuesta algo más, así que se lleva la cuenta de cuánto cuestan y cuántas se aciertan, según lo largo que
// sea el trozo que coincide, y solo se propone lo que sale a cuenta.
use std::collections::HashMap;

const VECES: [f64; 4] = [0.35, 0.6, 0.8, 0.9]; // (lo que se acierta, antes de saber nada)

pub struct Copiador {
    todo: Vec<u32>,
    donde: HashMap<[u32; 3], [usize; 2]>, // (tras esas tres fichas: la última vez, y la anterior)
    cuenta: [[f64; 2]; 4],                // (aciertos y fallos, por clases)
    una: f64,                             // (segundos de una pasada normal)
    extra: f64,                           // (cuánto cuesta cada ficha propuesta, en pasadas)
    clase: usize,
    sin: usize,
    pub propuestas: usize,
    pub aciertos: usize,
}

impl Copiador {
    pub fn new(ids: &[u32]) -> Copiador {
        let mut c = Copiador { todo: Vec::with_capacity(ids.len() + 1024), donde: HashMap::with_capacity(ids.len() + 1024), cuenta: [[0.0; 2]; 4], una: 0.0, extra: 0.15, clase: 0, sin: 0, propuestas: 0, aciertos: 0 };
        ids.iter().for_each(|t| c.push(*t));
        c
    }

    pub fn push(&mut self, t: u32) {
        self.todo.push(t);
        let n = self.todo.len();
        if n >= 3 {
            let e = self.donde.entry([self.todo[n - 3], self.todo[n - 2], self.todo[n - 1]]).or_insert([0, 0]);
            *e = [n, e[0]];
        }
    }

    /// Dónde sigue lo que se acaba de escribir, y cuántas fichas coinciden.
    fn busca(&self) -> Option<(usize, usize)> {
        let n = self.todo.len();
        if n < 4 {
            return None;
        }
        let e = self.donde.get(&[self.todo[n - 3], self.todo[n - 2], self.todo[n - 1]])?;
        let j = if e[0] == n { e[1] } else { e[0] };
        if j == 0 {
            return None;
        }
        let igual = (0..j.min(32)).take_while(|k| self.todo[j - 1 - k] == self.todo[n - 1 - k]).count();
        Some((j, igual))
    }

    fn acierta(&self, clase: usize) -> f64 {
        let [s, f] = self.cuenta[clase];
        (s + 4.0 * VECES[clase]) / (s + f + 4.0)
    }

    /// Las fichas que se proponen ahora (o ninguna).  «marcas»: hasta cuántas aciertas se puede volver atrás sin repetir una pasada.
    pub fn propone(&mut self, most: usize, marcas: usize) -> Vec<u32> {
        if self.una <= 0.0 || most == 0 {
            return Vec::new();
        }
        let Some((j, igual)) = self.busca() else { return Vec::new() };
        self.clase = match igual {
            0..=4 => 0,
            5..=8 => 1,
            9..=16 => 2,
            _ => 3,
        };
        let p = self.acierta(self.clase);
        let most = most.min(self.todo.len() - j);
        let (mut mejor, mut cuantas, mut e, mut pk) = (1.03, 0, 0.0, 1.0);
        for k in 1..=most {
            pk *= p;
            e += pk;
            let repite = if k > marcas { p.powi(marcas as i32) - pk } else { 0.0 };
            let g = (1.0 + e) / (1.0 + self.extra * k as f64 + repite * (1.0 + self.extra));
            if g > mejor {
                (mejor, cuantas) = (g, k);
            }
        }
        if cuantas == 0 {
            self.sin += 1;
            if self.clase == 0 || self.sin < 40 {
                return Vec::new();
            }
            cuantas = 1; // (de vez en cuando se vuelve a probar: el texto cambia)
        }
        self.sin = 0;
        self.todo[j..j + cuantas.min(most)].to_vec()
    }

    pub fn normal(&mut self, segundos: f64) {
        self.una = if self.una == 0.0 { segundos } else { 0.9 * self.una + 0.1 * segundos.min(4.0 * self.una) };
    }

    pub fn aprende(&mut self, k: usize, bien: usize, segundos: f64, repetida: bool) {
        self.propuestas += k;
        self.aciertos += bien;
        let c = &mut self.cuenta[self.clase];
        for _ in 0..bien {
            *c = [c[0] * 0.98 + 1.0, c[1] * 0.98];
        }
        if bien < k {
            *c = [c[0] * 0.98, c[1] * 0.98 + 1.0];
        }
        if !repetida && self.una > 0.0 {
            let v = ((segundos / self.una - 1.0) / k as f64).clamp(0.0, 1.0);
            self.extra = 0.85 * self.extra + 0.15 * v;
        }
    }
}

#[cfg(test)]
mod pruebas {
    use super::*;

    #[test]
    fn copia_lo_que_ya_estaba() {
        let frase: Vec<u32> = (100..140).collect();
        let mut ids = frase.clone();
        ids.extend([1, 2, 3]);
        let mut c = Copiador::new(&ids);
        assert!(c.propone(7, 1).is_empty()); // (aún no se sabe lo que cuesta una pasada)
        c.normal(0.03);
        let mut pasadas = 0;
        let mut i = 0;
        while i < frase.len() {
            c.push(frase[i]);
            i += 1;
            let g = c.propone(7, 1);
            let bien = g.iter().zip(&frase[i..]).take_while(|(a, b)| a == b).count();
            if !g.is_empty() {
                c.aprende(g.len(), bien, 0.03 * (1.0 + 0.1 * g.len() as f64), false);
            }
            g[..bien].iter().for_each(|t| c.push(*t));
            i += bien;
            pasadas += 1;
        }
        assert!(pasadas <= 14, "{pasadas} pasadas para {} fichas", frase.len());
    }

    #[test]
    fn si_no_acierta_deja_de_proponer() {
        // Tres fichas que se repiten siempre, seguidas de algo distinto cada vez
        let mut ids = Vec::new();
        for i in 0..200u32 {
            ids.extend([7, 8, 9, 1000 + i]);
        }
        let mut c = Copiador::new(&ids);
        c.normal(0.03);
        let mut hechas = 0;
        for i in 0..200u32 {
            for t in [7, 8, 9] {
                c.push(t);
            }
            let g = c.propone(7, 1);
            if !g.is_empty() {
                hechas += 1;
                c.aprende(g.len(), 0, 0.03 * 1.15, false);
            }
            c.push(5000 + i);
        }
        assert!(hechas < 20, "{hechas}");
    }

    #[test]
    fn no_se_sale_del_texto() {
        let mut c = Copiador::new(&[1, 2, 3, 1, 2, 3]);
        c.normal(1.0);
        assert!(c.propone(7, 1).len() <= 3);
        assert!(Copiador::new(&[]).propone(7, 1).is_empty());
        let mut c = Copiador::new(&[5; 50]);
        c.normal(1.0);
        assert!(c.propone(7, 1).iter().all(|t| *t == 5));
    }
}
