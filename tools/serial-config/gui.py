"""Offline Windows prototype. COM names are inventory only; no hardware transport."""
import os
from decimal import Decimal, InvalidOperation
from pathlib import Path
import re
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from simulator import Client, Device, FIELDS, Fault, export_template, import_template, validate

SIM = "SIM  /  nlef407"
NAVY, TEAL, MUTED = "#15364a", "#00766d", "#486174"
TABS = {
    "无线网络": ["ssid","credential","ip_mode","address","prefix","gateway","dns"],
    "MQTT 与身份": ["host","port","tls","period","device","region","provider"],
    "时间与日志": ["clock","utc","zone","log","rate"],
    "告警与校准": ["temp_min","temp_max","tilt","offset","humidity","axis_x","axis_y","axis_z"],
}
ERROR_TEXT = {
    "INVALID_FIELD":"字段格式、范围或组合无效，请检查输入",
    "BAD_PACKET":"模板或数据格式无效",
    "VERSION":"板型、模板或协议版本不兼容",
    "NO_HISTORY":"当前没有可回滚的版本",
    "STALE_REV":"版本已改变，请重新读取后编辑",
    "TOO_LARGE":"配置超过传输限制",
    "TIMEOUT":"响应超时，请重新连接并确认结果",
    "BAD_STATE":"候选已失效，请重新暂存",
}


def ports():
    result = [SIM]
    if os.name=="nt":
        import winreg
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                r"HARDWARE\DEVICEMAP\SERIALCOMM") as key:
                for i in range(winreg.QueryInfoKey(key)[1]):
                    name = winreg.EnumValue(key,i)[1]
                    if isinstance(name,str) and re.fullmatch(r"COM\d+",name):
                        result.append(name)
        except OSError:
            pass
    return result


def display(key,v):
    if key=="credential":
        return "●●●●●●●●" if v else "未设置"
    if FIELDS[key]["type"]=="centi":
        return f"{v/100:.2f}"
    return str(v)


def parse(key,v):
    kind = FIELDS[key]["type"]
    try:
        if kind=="centi":
            if not re.fullmatch(r"-?\d{1,4}(?:\.\d{1,2})?",v):
                raise ValueError
            return int(Decimal(v)*100)
        if kind=="int":
            return int(v)
        return v
    except (ValueError,InvalidOperation):
        raise Fault("INVALID_FIELD",key) from None


class App:
    def __init__(self,root):
        self.root = root
        self.device = Device()
        self.client = self.pending = None
        self.updating = False
        self.saved = {}
        self.actions, self.vars, self.entries, self.pages = [], {}, {}, {}
        root.title("冷链监测仪 · 离线配置工作台")
        root.geometry("1120x740")
        root.minsize(960,660)
        root.configure(bg="#edf3f5")
        style = ttk.Style(root)
        style.theme_use("clam")
        style.configure(".",font=("Microsoft YaHei UI",10),foreground=NAVY)
        for name in ("TFrame","TLabel","TCheckbutton"):
            style.configure(name,background="white")
        style.configure("TButton",background="#e9f0f4",padding=(10,7),borderwidth=0)
        style.map("TButton",background=[("active","#cfe2ea")])
        style.configure("Go.TButton",background=TEAL,foreground="white")
        style.map("Go.TButton",background=[("disabled","#c6d1d5"),("active","#005c54")],
                  foreground=[("disabled","#4c6272")])
        style.configure("TNotebook",background="white",borderwidth=0)
        style.configure("TNotebook.Tab",padding=(11,9),background="#edf3f5")
        style.map("TNotebook.Tab",background=[("selected",TEAL)],foreground=[("selected","white")])
        style.configure("Treeview",rowheight=29,fieldbackground="white")
        style.configure("Treeview.Heading",background="#edf3f5",padding=6)
        header = tk.Frame(root,bg=NAVY,padx=22,pady=14)
        header.pack(fill="x")
        tk.Label(header,text="冷链监测仪   /   离线配置",font=("Microsoft YaHei UI",16,"bold"),
                 fg="white",bg=NAVY).pack(side="left")
        tk.Label(header,text="SIM v1     ·     实板只枚举     ·     网络隔离",
                 font=("Microsoft YaHei UI",10),fg="#96e5d4",bg=NAVY).pack(side="right")
        bar = ttk.Frame(root,padding=12)
        bar.pack(fill="x",padx=16,pady=(14,8))
        self.port = ttk.Combobox(bar,values=ports(),state="readonly",width=19)
        self.port.current(0)
        self.port.pack(side="left")
        self.refresh = ttk.Button(bar,text="刷新",command=self.refresh_ports)
        self.refresh.pack(side="left",padx=6)
        self.connect_btn = ttk.Button(bar,text="连接",command=self.connect,style="Go.TButton")
        self.connect_btn.pack(side="left")
        self.state = tk.StringVar(value="未连接   ·   选择 SIM 体验完整流程")
        ttk.Label(bar,textvariable=self.state,foreground=TEAL).pack(side="left",padx=14)
        self.button(bar,"读取配置",self.read,side="right")
        self.button(bar,"设备能力",self.capabilities,side="right")
        self.status = tk.StringVar(value="仅使用虚构配置。没有真实串口写入、网络请求或凭据输入。")
        tk.Label(root,textvariable=self.status,anchor="w",bg=NAVY,fg="white",
                 padx=18,pady=9,font=("Microsoft YaHei UI",10)).pack(side="bottom",fill="x")
        controls = ttk.Frame(root,padding=10)
        controls.pack(side="bottom",fill="x",padx=16,pady=(8,12))
        self.button(controls,"导入模板",lambda:self.transfer(False))
        self.button(controls,"导出模板",lambda:self.transfer(True))
        self.button(controls,"回滚",lambda:self.restore("ROLLBACK"))
        self.button(controls,"恢复出厂",lambda:self.restore("FACTORY_RESET"))
        self.button(controls,"联网测试 · 模拟",self.network)
        self.save_btn = self.button(controls,"只保存配置",self.save,side="right",primary=True)
        self.button(controls,"校验并暂存",self.stage,side="right")
        self.button(controls,"放弃",self.read,side="right")
        self.save_btn.configure(state="disabled")
        main = ttk.Frame(root,padding=12)
        main.pack(fill="both",expand=True,padx=16)
        main.rowconfigure(0,weight=1)
        main.columnconfigure(0,weight=3,minsize=480)
        main.columnconfigure(1,weight=2,minsize=360)
        self.tabs = ttk.Notebook(main)
        self.tabs.grid(row=0,column=0,sticky="nsew",padx=(0,12))
        for title,keys in TABS.items():
            tab = ttk.Frame(self.tabs,padding=(14,12))
            self.tabs.add(tab,text=title)
            tab.columnconfigure(1,weight=1)
            for i,key in enumerate(keys):
                f = FIELDS[key]
                self.pages[key]=tab
                ttk.Label(tab,text=f["label"]).grid(row=i,column=0,sticky="w",pady=7,padx=(0,12))
                if f["type"]=="bool":
                    var = tk.BooleanVar()
                    control = ttk.Checkbutton(tab,text="●●●●●●●●   只模拟设置状态",variable=var)
                else:
                    var = tk.StringVar()
                    if f["type"]=="choice":
                        control = ttk.Combobox(tab,textvariable=var,values=f["rules"],state="readonly")
                    else:
                        control = ttk.Entry(tab,textvariable=var)
                self.vars[key],self.entries[key] = var,control
                control.grid(row=i,column=1,sticky="ew",ipady=3)
                var.trace_add("write",self.edited)
            note={"无线网络":"静态地址仅在 Static 模式生效。请使用虚构网络。",
                  "MQTT 与身份":"仅演示设备别名和服务策略，不接收云密钥。",
                  "时间与日志":"UTC 格式  YYYY-MM-DDThh:mm:ssZ",
                  "告警与校准":"温度范围 −40 至 125 °C，倾角范围 5 至 90°。"}[title]
            ttk.Label(tab,text=note,foreground=MUTED,wraplength=415).grid(
                row=len(keys),column=0,columnspan=2,sticky="w",pady=(10,0))
        right = ttk.Frame(main,padding=(12,5))
        right.grid(row=0,column=1,sticky="nsew")
        ttk.Label(right,text="变更预览",font=("Microsoft YaHei UI",13,"bold")).pack(anchor="w")
        self.hint = tk.StringVar(value="连接后读取模拟设备的已保存值")
        ttk.Label(right,textvariable=self.hint,foreground=MUTED,wraplength=350).pack(anchor="w",pady=8)
        grid = ttk.Frame(right)
        grid.pack(fill="both",expand=True)
        self.diff = ttk.Treeview(grid,columns=("field","old","new"),show="headings",height=9)
        for col,label,width in (("field","字段",135),("old","已保存",95),("new","候选",95)):
            self.diff.heading(col,text=label)
            self.diff.column(col,width=width,minwidth=55)
        scroll = ttk.Scrollbar(grid,orient="vertical",command=self.diff.yview)
        self.diff.configure(yscrollcommand=scroll.set)
        scroll.pack(side="right",fill="y")
        self.diff.pack(fill="both",expand=True)
        self.diff.bind("<Double-1>",self.detail)
        ttk.Label(right,text="双击可查看完整差异。保存后仍保持离线。",
                  foreground=MUTED).pack(anchor="w",pady=8)
        self.enabled(False)

    def button(self,parent,label,fn,side="left",primary=False):
        b = ttk.Button(parent,text=label,command=lambda:self.guard(fn),
                       style="Go.TButton" if primary else "TButton")
        b.pack(side=side,padx=3)
        self.actions.append(b)
        return b

    def guard(self,fn):
        try:
            fn()
        except Fault as e:
            if e.field in self.pages:
                self.tabs.select(self.pages[e.field])
                self.entries[e.field].focus_set()
            name = FIELDS[e.field]["label"]+" · " if e.field in FIELDS else ""
            self.status.set(name+ERROR_TEXT.get(e.code,"操作未完成")+"  ["+e.code+"]")
        except (OSError,UnicodeError):
            self.status.set("操作未完成，请检查模板编码或文件权限。")

    def refresh_ports(self):
        self.port.configure(values=ports())
        self.port.current(0)

    def enabled(self,on):
        for b in self.actions:
            b.configure(state="normal" if on else "disabled")
        for k,w in self.entries.items():
            state = "readonly" if FIELDS[k]["type"]=="choice" else "normal"
            if k in ("address","prefix","gateway","dns") and self.vars["ip_mode"].get()!="Static":
                state = "disabled"
            w.configure(state=state if on else "disabled")
        self.port.configure(state="disabled" if on else "readonly")
        self.refresh.configure(state="disabled" if on else "normal")
        self.save_btn.configure(state="normal" if on and self.pending else "disabled")

    def connect(self):
        if self.client:
            self.client.request("EXIT")
            self.client = self.pending = None
            self.connect_btn.configure(text="连接")
            self.state.set("未连接")
            self.diff.delete(*self.diff.get_children())
            self.hint.set("断开后暂存失效，已保存版本保留在进程内")
            self.status.set("已断开模拟设备。")
            self.enabled(False)
            return
        if self.port.get()!=SIM:
            self.state.set("实板连接已禁用")
            self.status.set("本阶段只枚举 COM 端口。请选择 SIM，不会打开设备。")
            return
        client = Client(self.device)
        client.connect()
        self.client = client
        self.connect_btn.configure(text="断开")
        self.read()

    def capabilities(self):
        caps = self.client.request("GET_CAPS")
        messagebox.showinfo("设备能力",f"协议 CC1  /  {caps[0]}    模型 v{caps[1]}\n"
            f"{len(caps[2])} 个字段    单帧 {caps[3]} B    逻辑包 {caps[4]} B\n"
            "支持暂存、回滚、恢复出厂和故障模拟。\n真实串口、配对和联网均未启用。")

    def fill(self,values):
        self.updating=True
        try:
            for key,v in values.items():
                self.vars[key].set(v if key=="credential" else display(key,v))
        finally:
            self.updating=False
        self.enabled(True)

    def read(self):
        self.client.abort()
        self.saved = self.client.read()
        self.pending = None
        self.fill(self.saved)
        self.diff.delete(*self.diff.get_children())
        self.state.set(f"已连接模拟设备   ·   版本 {self.client.rev}   ·   27 个字段")
        self.hint.set("编辑后选择“校验并暂存”")
        self.status.set("已读取设备快照，未触发联网。")

    def edited(self,*_):
        if self.updating or not self.client:
            return
        if self.client.active:
            self.client.abort()
        self.pending = None
        self.diff.delete(*self.diff.get_children())
        self.hint.set("草案已变更，请重新校验并暂存")
        self.status.set("编辑中，设备已保存值保持不变。")
        self.enabled(True)

    def values(self):
        return validate({k:parse(k,v.get()) for k,v in self.vars.items()})

    def stage(self,action="BEGIN"):
        self.pending = None
        self.save_btn.configure(state="disabled")
        self.diff.delete(*self.diff.get_children())
        patch = {}
        if action=="BEGIN":
            patch = {k:v for k,v in self.values().items() if self.saved[k]!=v}
        changes = self.client.stage(patch,action)
        for k,(old,new) in changes.items():
            self.diff.insert("","end",values=(FIELDS[k]["label"],display(k,old),display(k,new)))
        if not changes and action=="BEGIN":
            self.client.abort()
            self.hint.set("没有待保存的变化")
            return
        self.pending=action
        label = {"BEGIN":"修改","ROLLBACK":"回滚","FACTORY_RESET":"恢复出厂"}[action]
        self.hint.set(f"{label}  ·  {len(changes)} 项变化  ·  已暂存")
        self.status.set("请核对右侧差异。选择“只保存配置”才会提交。")
        self.save_btn.configure(state="normal")

    def detail(self,event):
        item = self.diff.identify_row(event.y)
        if item:
            k,a,b=self.diff.item(item,"values")
            messagebox.showinfo(k,f"已保存    {a}\n候选值    {b}")

    def save(self):
        if not self.pending:
            return
        prompt = {"BEGIN":"提交已预览的配置？","ROLLBACK":"确认回退至上一个版本？",
                  "FACTORY_RESET":"恢复默认值并清除回滚历史？"}[self.pending]
        if messagebox.askyesno("确认模拟设备变更",prompt+"\n此操作不会联网。"):
            rev = self.client.commit()
            self.read()
            self.status.set(f"已保存并回读版本 {rev}，保持离线。模拟数据仅在本次进程内保留。")

    def restore(self,action):
        if messagebox.askyesno("建立恢复候选","放弃当前草案并预览恢复结果？"):
            self.read()
            self.stage(action)

    def network(self):
        if self.client.test_network()=="SIMULATED_ONLY":
            self.status.set("仅模拟联网测试动作，未发起网络请求，未验证连通性，未提交配置。")

    def transfer(self,export):
        if export:
            data=export_template(self.values())
            filename=filedialog.asksaveasfilename(defaultextension=".json",filetypes=[("JSON","*.json")])
            if filename:
                Path(filename).write_text(data,encoding="utf-8")
                self.status.set("已导出脱敏模板，未包含网络地址、SSID、身份或凭据。")
        else:
            filename=filedialog.askopenfilename(filetypes=[("JSON","*.json")])
            if filename:
                with open(filename,"rb") as file:
                    raw=file.read(32769)
                if len(raw)>32768:
                    raise Fault("TOO_LARGE")
                patch=import_template(raw.decode("utf-8-sig"))
                self.edited()
                self.fill(patch)
                self.status.set("模板已导入草案，请校验并预览。设备未更改。")


if __name__=="__main__":
    window=tk.Tk()
    App(window)
    window.mainloop()
