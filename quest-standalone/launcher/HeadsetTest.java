package org.triaevum.android;

/** Run after compiling Headset.java and this file with javac --release 8. */
public final class HeadsetTest {
    private static void check(String model,String device,String expected){
        String got=Headset.unsupported(model,device);
        if(expected==null?got!=null:!expected.equals(got))throw new AssertionError(model+" / "+device+": "+got);
    }
    public static void main(String[] args){
        check("Quest 2","hollywood","Quest 2");
        check("Quest_2",null,"Quest 2");
        check("Quest Pro","seacliff","Quest Pro");
        check("Quest 3","eureka",null);
        check("Quest 3S","panther",null);
        check("Quest","monterey",null);
        check("","",null);
        check(null,null,null);
        for(String name:new String[]{"Quest 2","Quest Pro"}){
            String text=Headset.reason(name);
            if(!text.contains("only supports Quest 3") || !text.contains(name) || !text.contains("Vulkan 1.2"))throw new AssertionError(text);
        }
        System.out.println("Headset checks passed");
    }
}
