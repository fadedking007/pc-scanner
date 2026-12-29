// Tests the parts of PC Scanner Temps that need no sensors. Compile it together with the files in Source/PC Scanner Temps.
using System;using System.Collections.Generic;using System.IO;
static class T{static int bad;static void Check(string n,object got,object want){bool ok=""+got==""+want;if(!ok)bad++;Console.WriteLine((ok?"ok  : ":"FAIL: ")+n+" -> "+got);}
static List<Row> L(params object[] a){var l=new List<Row>();for(int i=0;i<a.Length;i+=2)l.Add(new Row("x",(string)a[i],Convert.ToDouble(a[i+1])));return l;}
static int Main(string[] a){var none=L();string how;Pick p=new Pick();
Check("Intel",p.Cpu(L("CPU Core #1",55,"CPU Package",61,"Core Max",63,"Core Average",50),none,none,none,5,out how)+" "+how,"61 the CPU's own sensor");
Check("Ryzen",p.Cpu(L("Core (Tctl/Tdie)",58.5,"CCD1 (Tdie)",70),none,none,none,5,out how),"58.5");
Check("Ryzen with an offset",p.Cpu(L("Core (Tctl)",78,"Core (Tdie)",68),none,none,none,5,out how),"78");
Check("old CPU with only cores",p.Cpu(L("CPU Core #1",41,"CPU Core #2",44),none,none,none,5,out how),"44");
Check("no driver: zeros don't count",p.Cpu(L("CPU Package",0),none,none,none,5,out how)+how,"-1");
p=new Pick();var b=L("System",35,"CPU",48,"CPU VRM",70);Check("motherboard waits until it moves",p.Cpu(none,b,none,none,5,out how),"-1");b[1].Value=52;Check("then it's used",p.Cpu(none,b,none,none,20,out how)+" "+how,"52 the motherboard's sensor");
p=new Pick();double v=0;for(int i=0;i<9;i++)v=p.Cpu(none,none,L("TZ00",27.8),L("TZ00",28),i*12,out how);Check("the fake 28 degrees never shows",v,"-1");
p=new Pick();p.Cpu(none,none,L("TZ00",50),none,5,out how);Check("a laptop's real firmware sensor",p.Cpu(none,none,L("TZ00",55),none,30,out how)+" "+how,"55 the PC's firmware (ACPI)");
p=new Pick();p.Cpu(none,none,L("TZ00",28),none,5,out how);p.Cpu(none,none,L("TZ00",30),none,5,out how);for(int i=0;i<6;i++)v=p.Cpu(none,none,L("TZ00",30),none,95,out how);Check("cold while the CPU works hard is dropped",v,"-1");
Check("graphics",Pick.Gpu(L("GPU Hot Spot",70,"GPU Core",60,"GPU Memory Junction",80)),"60");Check("AMD graphics",Pick.Gpu(L("GPU Hot Spot",70,"GPU Core",61)),"61");
Reading r=new Reading{When=5,Cpu=61.04,Gpu=-1,How="a|b\nc"};r.Rows.Add(new Row("Intel|Core","CPU\nPackage",61.04));string t=r.ToText(7);Reading q=Reading.FromText(t+"\0\0");Check("there and back",q.Cpu+" "+q.Gpu+" "+q.How+" "+q.Rows[0].Part+" "+q.Rows[0].Name,"61 -1 a b c Intel Core CPU Package");
Check("half written is refused",Reading.FromText(t.Replace("END 7","END 6"))==null&&Reading.FromText(t.Substring(0,30))==null&&Reading.FromText("")==null,"True");
for(int i=0;i<3000;i++)r.Rows.Add(new Row("part","sensor number "+i,50));Check("never too long",System.Text.Encoding.UTF8.GetByteCount(r.ToText(1))<Shared.Size&&Reading.FromText(r.ToText(1)).Rows.Count>500,"True");
var x=new System.Xml.XmlDocument();x.LoadXml(SetupWindow.TaskText(@"C:\Program Files\A & B\x.exe").Replace("UTF-16","utf-8"));Check("the task is proper XML",x.GetElementsByTagName("Command")[0].InnerText,@"C:\Program Files\A & B\x.exe");
Reading d=new Reading{When=1,Cpu=61.4,Gpu=47,How="the CPU's own sensor"};object[] z={"Intel Core i9-12900K","CPU Package",61.4,"Intel Core i9-12900K","Core Max",61.4,"Intel Core i9-12900K","P-Core #1",55.0,"Intel Core i9-12900K","P-Core #2",58.0,"Intel Core i9-12900K","P-Core #3",61.0,"Intel Core i9-12900K","E-Core #1",52.0,"NVIDIA GeForce RTX 4070 Ti SUPER","GPU Core",47.0,"NVIDIA GeForce RTX 4070 Ti SUPER","GPU Hot Spot",56.3,"MSI PRO Z690-A","System",34.0,"MSI PRO Z690-A","VRM MOS",42.0,"MSI PRO Z690-A","PCH",51.0};for(int i=0;i<z.Length;i+=3)d.Rows.Add(new Row((string)z[i],(string)z[i+1],(double)z[i+2]));File.WriteAllText("/tmp/demo.txt",d.ToText(3));
return bad;}}
