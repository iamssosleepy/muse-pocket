package tw.eric.musepocket;
public class PlaceTest {
 public static void main(String[] args){
  assert PlaceName.choose("新北市淡水區","新北市",null,null).equals("淡水區");
  assert PlaceName.choose("新民里","蘆洲區","新北市",null).equals("蘆洲區");
  assert PlaceName.choose("中山路","台北市",null,null).equals("台北市");
  assert PlaceName.choose(null,"Shinjuku",null,null).equals("Shinjuku");
  assert PlaceName.choose(null,"San Francisco",null,null).equals("San Francisco");
  assert PlaceName.choose(null,null,null,null).isEmpty();
  assert PlaceName.clean("123 Address").isEmpty();
  assert PlaceName.clean("abc,D").isEmpty();
  assert PlaceName.clean("北".repeat(14)).isEmpty();
  assert PlaceName.frame("L100,200","").equals("L100,200");
  assert PlaceName.frame("L100,200","淡水區").equals("L100,200,淡水區");
  System.out.println("PASS district selection, city fallback, address exclusion and legacy frames");
 }
}
