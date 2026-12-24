package org.triaevum.android;

/** Which headsets the game cannot run on, and what setup tells their players. */
final class Headset {
    private Headset(){}
    /** The name of a headset whose graphics driver lacks Vulkan 1.2, from Build.MODEL and Build.DEVICE; null for any other. */
    static String unsupported(String model,String device){
        String m=String.valueOf(model).replace('_',' ').trim(),d=String.valueOf(device).trim();
        if(m.equalsIgnoreCase("Quest 2") || d.equalsIgnoreCase("hollywood"))return "Quest 2";
        if(m.equalsIgnoreCase("Quest Pro") || d.equalsIgnoreCase("seacliff"))return "Quest Pro";
        return null;
    }
    static String reason(String name){
        return "OcarinaQuest only supports Quest 3.\nThe game needs Vulkan 1.2 graphics, and the "+name+"'s graphics driver only offers Vulkan 1.1.";
    }
}
