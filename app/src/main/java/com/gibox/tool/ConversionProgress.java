package com.gibox.tool;

/** Per-job progress travels with the coroutine. Only completed stages advance the percentage. */
final class ConversionProgress {
    interface Listener { void changed(String step,int percent); }
    static final ThreadLocal<ConversionProgress> current=new ThreadLocal<>();
    private final int total;
    private final Listener listener;
    private int index,percent=-1;
    private String last="";
    private long updated;
    ConversionProgress(int count,Listener listener){this.total=Math.max(1,count);this.listener=listener;}
    static void at(String stage,int value){
        ConversionProgress job=current.get();
        if(job!=null)job.report(stage,value);
    }
    synchronized void item(int i){index=i;report("正在准备转换",0);}
    synchronized void report(String stage,int value){
        int next=Math.max(percent,(int)((100L*index+Math.max(0,Math.min(100,value)))/total));
        String text=total==1?stage:stage+"（"+(index+1)+"/"+total+"）";
        long now=System.nanoTime();
        if(next==percent&&(text.equals(last)||now-updated<60_000_000L))return;
        last=text;percent=next;updated=now;
        listener.changed(text,next);
    }
    synchronized String diagnostic(){return last+" "+Math.max(percent,0)+"%";}
}
