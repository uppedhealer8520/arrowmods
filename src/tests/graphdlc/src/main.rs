// cmp <map.cells> <dump> <step> [patch]: run graphdlc against the real game's per-tick signals.
use graphdlc_engine::*; use graphdlc_engine::consts::*; use std::collections::{HashMap,BTreeMap}; use std::io::Read;
type C=(u8,u8,bool,u8,u16);
struct V<'a>(i32,i32,&'a [C;256]);
impl<'a> ChunkView for V<'a>{fn coords(&self)->(i32,i32){(self.0,self.1)} fn get_arrow(&self,i:usize)->C{self.2[i]}}
struct W{ch:Vec<(i32,i32,Box<[C;256]>)>}
impl WorldSource for W{type Chunk=V<'static>;
 fn for_each_chunk<F:FnMut(V<'static>)>(&self,mut f:F){for c in &self.ch{let r:&'static [C;256]=unsafe{std::mem::transmute(&*c.2)};f(V(c.0,c.1,r))}}
 fn revision(&self)->u64{0} fn is_dirty(&self)->bool{false} fn clear_dirty(&self){}
 fn inspect_button(&self,_:u32,_:usize,_:u8,_:u8)->(bool,bool){(false,false)}}
impl WorldSink for W{fn get_arrow_info(&self,c:u32,i:usize)->(u8,u8,u16){let a=self.ch[c as usize].2[i];(a.0,a.3,a.4)}
 fn set_arrow_signal(&mut self,c:u32,i:usize,s:u8){self.ch[c as usize].2[i].3=s} fn mark_chunk_dirty(&mut self,_:u32){}}
fn main(){let a:Vec<String>=std::env::args().collect(); let step:u32=a[3].parse().unwrap(); let patch=a.len()>4;
 let b=std::fs::read(&a[1]).unwrap(); let mut m:HashMap<(i32,i32),usize>=HashMap::new(); let mut w=W{ch:vec![]}; let mut pos=vec![];
 for r in b.chunks_exact(24){let v:Vec<i32>=r.chunks_exact(4).map(|x|i32::from_le_bytes(x.try_into().unwrap())).collect();
  let k=(v[0]>>4,v[1]>>4); let i=*m.entry(k).or_insert_with(||{w.ch.push((k.0,k.1,Box::new([(0,0,false,0,0);256])));w.ch.len()-1});
  let l=((v[1]&15)*16+(v[0]&15)) as usize; w.ch[i].2[l]=(v[2] as u8,v[3] as u8,v[4]!=0,0,v[5] as u16); pos.push((i,l,v[0],v[1],v[2]));}
 let w0:Vec<Vec<u8>>=w.ch.iter().map(|c|c.2.iter().map(|a|a.1).collect()).collect();
 let mut c=GraphCompiler::new(); let mut s=GraphState::new();
 if std::env::var("NOOPT").is_ok(){c.optimization_enabled=false;}
 if let Err(e)=c.compile(&w,&mut s){println!("unsupported type {}",e.arrow_type);return}
 let mut f=std::io::BufReader::with_capacity(1<<20,std::fs::File::open(&a[2]).unwrap());
 let mut rd=||->Option<i32>{let mut b=[0u8;4]; f.read_exact(&mut b).ok()?; Some(i32::from_le_bytes(b))};
 let mut game=vec![0u8;pos.len()]; let mut t=0u32; let mut owed=0u32; let mut bad:BTreeMap<(i32,i32),(u32,String)>=BTreeMap::new(); let mut lit=0u64;
 let at:HashMap<(i32,i32),usize>=if std::env::var("RAWHOLD").is_ok(){HashMap::new()}else{pos.iter().enumerate().filter(|(_,p)|p.4==3).map(|(i,p)|((p.2,p.3),i)).collect()};
 let rot=|i:usize|{let p=pos[i];w0[p.0][p.1]&3};
 'o: while let Some(np)=rd(){
  let mut press=vec![]; for _ in 0..np{press.push(rd().unwrap() as usize)}
  // a held button facing an active blocker (before this tick) stays off
  let held_ok:Vec<bool>=press.iter().map(|&i|{if i<1<<30{return true} let p=pos[i-(1<<30)];
   ![(0,1,0),(-1,0,1),(0,-1,2),(1,0,3)].iter().any(|&(dx,dy,r)|at.get(&(p.2+dx,p.3+dy)).map_or(false,|&b|game[b]!=0&&rot(b)==r))}).collect();
  let nc=rd().unwrap(); for _ in 0..nc{let i=rd().unwrap() as usize; game[i]=rd().unwrap() as u8;} lit+=nc as u64;
  if np>0&&owed>0{s.run_ticks_fast(owed);owed=0;}
  for &i in &press{if i<1<<30{let p=pos[i];let n=s.chunks[p.0].nodes[p.1]; s.set_node_signal(n,NODE_SIGNAL_ACTIVE);}}
  owed+=1;
  if owed==step||np>0{s.run_ticks_fast(owed);owed=0;
   for (j,&i) in press.iter().enumerate(){if i>=1<<30&&held_ok[j]{let p=pos[i-(1<<30)];let n=s.chunks[p.0].nodes[p.1]; s.set_node_signal(n,NODE_SIGNAL_ACTIVE);}}
   GraphSync::sync_signals_to_world(&mut w,&mut s,c.chunk_count);
   let mut n=0; let mut first=String::new(); let mut ty:BTreeMap<i32,u32>=BTreeMap::new();
   for (i,p) in pos.iter().enumerate(){let mut g=w.ch[p.0].2[p.1].3; if g==1&&(p.4==27||p.4==28)&&w.ch[p.0].2[p.1].4&15==0{g=7;} if g!=game[i]{
     n+=1; *ty.entry(p.4).or_default()+=1; let d=format!("({},{}) type {} game {} graphdlc {}",p.2,p.3,p.4,game[i],g); if first.is_empty(){first=d.clone();}
     if patch{bad.entry((p.2.div_euclid(32),p.3.div_euclid(32))).or_insert((t,d));}}}
   if n>0&&!patch{println!("DIFFERS at tick {t}: {n} of {} arrows, by type {ty:?}, first {first}",pos.len());return}
  }
  t+=1; if t==u32::MAX{break 'o}
 }
 if patch{println!("{t} ticks, {} patches differ, {} changes",bad.len(),lit); for (k,v) in bad.iter().take(12){println!("  patch {k:?} tick {} {}",v.0,v.1)}
  let mut h:BTreeMap<String,u32>=BTreeMap::new(); for v in bad.values(){let w:Vec<&str>=v.1.split(' ').collect(); *h.entry(w[1..].join(" ")).or_default()+=1;} println!("  {h:?}");}
 else{println!("same, {t} ticks, {lit} signal changes")}
}
