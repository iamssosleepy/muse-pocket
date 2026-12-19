package tw.eric.musepocket;
final class RetryDelay {
 private int failures;
 private static final int[] SECONDS={30,60,120,300};
 int next(){
  int delay=SECONDS[failures];
  if(failures<SECONDS.length-1)failures++;
  return delay;
 }
 void reset(){failures=0;}
}
