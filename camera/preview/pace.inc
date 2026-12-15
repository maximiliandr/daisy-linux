// Start with headroom during Venus initialisation. Increase preview only
// after clean input, and keep a lower ceiling for the rest of a busy shot.
struct DisplayRate {
 unsigned level=0,ceiling=2,lastLoss=0,previousMisses=0;
 uint64_t checked=0;
 void reset(bool denoise){
  *this=DisplayRate{};
  level=denoise?1u:2u;
  ceiling=denoise?2u:3u;
 }
 uint64_t interval(uint64_t now,unsigned loss){
  constexpr uint64_t periods[]={100000000ULL,80000000ULL,66666667ULL,50000000ULL};
  if(!checked){checked=now;lastLoss=loss;}
  if(now-checked>=800000000ULL){
   unsigned misses=loss>=lastLoss?loss-lastLoss:0;
   auto prior=level;
   if(misses>=2||(misses&&previousMisses)){
    if(level)ceiling=--level;
    else ceiling=0;
    previousMisses=0;
   }else if(!misses&&level<ceiling){
    ++level;previousMisses=0;
   }else previousMisses=misses;
   if(prior!=level)std::cout<<"DISPLAY_PACE from_ns="<<periods[prior]<<" to_ns="<<periods[level]<<" missing="<<misses<<std::endl;
   lastLoss=loss;checked=now;
  }
  return periods[level];
 }
};
