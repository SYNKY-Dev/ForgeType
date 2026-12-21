// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Drawing;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Windows.Forms;

[assembly: AssemblyVersion("0.14.0.2")]
[assembly: AssemblyCompany("SYNKY")]
[assembly: AssemblyTitle("TypeForge for OBS")]
[assembly: AssemblyProduct("TypeForge for OBS")]
internal static class Setup {
    const string Title = "TypeForge 0.14.0 Beta 2  |  OBS 설치";
    static readonly string Root = Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData);
    static string Digest(byte[] bytes) {
        using (var hash = SHA256.Create()) return BitConverter.ToString(hash.ComputeHash(bytes)).Replace("-","");
    }
    static byte[] Payload(string resource, string digest) {
        using (var src = Assembly.GetExecutingAssembly().GetManifestResourceStream(resource))
        using (var buffer = new MemoryStream()) {
            src.CopyTo(buffer);
            byte[] content = buffer.ToArray();
            if (Digest(content) != digest) throw new InvalidDataException("내장 플러그인 검사에 실패했습니다.");
            return content;
        }
    }
    static bool Elevated() {
        return new WindowsPrincipal(WindowsIdentity.GetCurrent()).IsInRole(WindowsBuiltInRole.Administrator);
    }
    static string Folder(string root, params string[] names) {
        foreach (var part in names) {
            root = Path.Combine(root,part);
            if (!Directory.Exists(root)) Directory.CreateDirectory(root);
            if ((File.GetAttributes(root) & FileAttributes.ReparsePoint)!=0)
                throw new IOException("연결된 폴더에는 설치하지 않습니다.");
        }
        return root;
    }
    static string Destination(string root) {
        var folder = Folder(root,"obs-studio","plugins","typing-privacy");
        Folder(folder,"data","locale");
        return Path.Combine(Folder(folder,"bin","64bit"),"typing-privacy.dll");
    }
    static void Install(string root) {
        byte[] content = Payload("plugin", Integrity.Sha);
        byte[] activity = Payload("activity", Integrity.Activity);
        string path = Destination(root);
        string helper = Path.Combine(Path.GetDirectoryName(path), "TypeForge-Activity-0140B2.exe");
        bool present = File.Exists(path);
        bool current = false;
        if (present) {
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint)!=0)
                throw new IOException("연결된 파일은 변경하지 않습니다.");
            var hash = Digest(File.ReadAllBytes(path));
            current = hash == Integrity.Sha;
            if (!current &&
                hash!="39559D4383BCA2F8CFFBEDB47DA1F42F2DC3CA58BDFBFC66103BFF674DFC875B" &&
                hash!="FDBA90FBB09A5D8A066B8C9682BD4C59D242F318F71D17FCE181B3F1ECBE5E56" &&
                hash!="9A8523CFF993B623C248A495028D4833C121B6B3B177D7FEDD5F67A966A409EA" &&
                hash!="4D84F9511E9D86516AFACA457AB70CE6FB80412C2364C98AA8B730F151D76A34" &&
                hash!="6528F7E15B8496330A3067B1256B350F6BE3D9D48046A87AED897FA016863728" &&
                hash!="F9BDED9EC080F9F48A7AFCB850E2FA9F853F422F14BBFD3F6169556FC463F2D6" &&
                hash!="CD3D9D84521004C3AC55571B0B53F80ED44D2FE2DDB05F5773CD821D652FE0B4" &&
                hash!="E2E201B59D436A81F19D4A81900923EF1CA480DE2568D4E8C697404A3886C730" &&
                hash!="D1723859C5E0345FCB9EEC41F893E345B2705DD8ECD21800F7EDB1937753A7B5" &&
                hash!="58FA35213EC70E036805CEF5415F9B88388F8D5EB99E5672099D0D80A572AC61" &&
                hash!="A88580479B693947D646685F1A15ADCC4102314AEF03435E46F4757192620242" &&
                hash!="FB8B93D1ACD9FDF994FF68415226255A533BF7A9AA9EA05CAA121D9BCD7891C2" &&
                hash!="02597B8374708AAC6524E9BD859D1519242440F139F232CE46F032DD01DF6271" &&
                hash!="7A46CD423A30D3A05A2940E5E196D3F4F41EE818D164171DBD57FEC5EB0F73F7" &&
                hash!="2B4C41ED3FFCE1B8C910FB3CE09BBED8F39370B3CED1D45120AB082A72384FF9" &&
                hash!="77C3155BC0140E9098C654BB94DEECF61D5A2CD2BD9A550A6742860A9128F97A" &&
                hash!="311FECCCDE3D08D935D6D88C98F278F27FEAB687DF24996876B07B67F1BFE87B")
                throw new IOException("알 수 없는 버전이 있습니다. 기존 파일을 유지했습니다. README의 수동 설치를 확인하세요.");
        }
        string keyboard = Path.Combine(Path.GetDirectoryName(path),"TypeForge-Keyboard-0140B2.exe");
        byte[] wizard = Payload("keyboard",Integrity.Keyboard);
        if (File.Exists(keyboard) && ((File.GetAttributes(keyboard) & FileAttributes.ReparsePoint)!=0 ||
            Digest(File.ReadAllBytes(keyboard))!=Integrity.Keyboard))
            throw new IOException("알 수 없는 등록 프로그램을 유지했습니다. 수동 설치 안내를 확인하세요.");
        if (File.Exists(helper)) {
            if ((File.GetAttributes(helper) & FileAttributes.ReparsePoint)!=0 ||
                Digest(File.ReadAllBytes(helper))!=Integrity.Activity)
                throw new IOException("알 수 없는 보조 프로그램을 유지했습니다. 수동 설치 안내를 확인하세요.");
        } else WriteVerified(helper, activity, Integrity.Activity, false);
        if (!File.Exists(keyboard)) WriteVerified(keyboard,wizard,Integrity.Keyboard,false);
        if (!current) WriteVerified(path, content, Integrity.Sha, present);
    }
    static void WriteVerified(string path, byte[] content, string expected, bool present) {
        string token = Guid.NewGuid().ToString("N");
        var temp = Path.Combine(Path.GetDirectoryName(path), token+".new");
        using (var stream = new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            stream.Write(content,0,content.Length);
        if(Digest(File.ReadAllBytes(temp))!=expected) throw new IOException("쓰기 검사 실패");
        if (present) File.Replace(temp,path,path+"."+token+".bak");
        else File.Move(temp,path);
        if(Digest(File.ReadAllBytes(path))!=expected) throw new IOException("설치 결과 검사 실패");
    }
    static void Request(string root) {
        string dir = Folder(root,"obs-studio","plugin_config","typing-privacy");
        var request = Path.Combine(dir,"attach-060.flag");
        if (File.Exists(request)) {
            if ((File.GetAttributes(request) & FileAttributes.ReparsePoint)!=0)
                throw new IOException("자동 적용 요청 파일을 확인하세요.");
            string value=File.ReadAllText(request);
            if (value!="1" && value!="0") throw new IOException("자동 적용 요청 파일을 확인하세요.");
        }
        File.WriteAllBytes(request,new byte[]{49});
    }
    static int Test() {
        string root = Path.Combine(Environment.CurrentDirectory,"test-"+Path.GetRandomFileName());
        Install(root); Install(root); Request(root);
        if(Digest(File.ReadAllBytes(Destination(root)))!=Integrity.Sha) return 3;
        if(File.ReadAllText(Path.Combine(root,@"obs-studio\plugin_config\typing-privacy\attach-060.flag"))!="1") return 4;
        var helper = Path.Combine(Path.GetDirectoryName(Destination(root)), "TypeForge-Activity-0140B2.exe");
        if (Digest(File.ReadAllBytes(helper))!=Integrity.Activity) return 7;
        string keyboard=Path.Combine(Path.GetDirectoryName(helper),"TypeForge-Keyboard-0140B2.exe");
        if (Digest(File.ReadAllBytes(keyboard))!=Integrity.Keyboard) return 10;
        File.WriteAllText(keyboard,"preserve");
        try { Install(root); return 11; }
        catch (IOException) { if (File.ReadAllText(keyboard)!="preserve") return 12; }
        root=Path.Combine(Environment.CurrentDirectory,"test-"+Path.GetRandomFileName());
        Install(root);
        helper=Path.Combine(Path.GetDirectoryName(Destination(root)), "TypeForge-Activity-0140B2.exe");
        File.WriteAllText(helper,"preserve");
        try { Install(root); return 8; }
        catch (IOException) { if (File.ReadAllText(helper)!="preserve") return 9; }
        string other = Path.Combine(root,"foreign");
        string path = Destination(other);
        File.WriteAllText(path,"preserve");
        try { Install(other); return 5; }
        catch (IOException) { return File.ReadAllText(path)=="preserve" ? 0 : 6; }
    }
    static string ObsDir {
        get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),@"obs-studio\bin\64bit"); }
    }
    static string LocalHome {
        get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"TypingPrivacy"); }
    }
    static string ObsPreference { get {return Path.Combine(LocalHome,"obs-timing-v1.dat");} }
    static bool ReadConsent() {
        try {
            return Directory.Exists(LocalHome) && (File.GetAttributes(LocalHome)&FileAttributes.ReparsePoint)==0 &&
                File.Exists(ObsPreference) && (File.GetAttributes(ObsPreference)&FileAttributes.ReparsePoint)==0 &&
                new FileInfo(ObsPreference).Length==1 && File.ReadAllBytes(ObsPreference)[0]==49;
        } catch {return false;}
    }
    static void WriteConsent(string dir,bool on) {
        string root=Folder(dir,"TypingPrivacy");
        string dst=Path.Combine(root,"obs-timing-v1.dat");
        if(File.Exists(dst) && (File.GetAttributes(dst)&FileAttributes.ReparsePoint)!=0)
            throw new IOException("연동 설정을 저장할 수 없습니다. 계정 폴더를 확인하세요.");
        var tmp=Path.Combine(root,Guid.NewGuid().ToString("N")+".tmp");
        using(var f=new FileStream(tmp,FileMode.CreateNew,FileAccess.Write,FileShare.None)) {
            f.WriteByte((byte)(on?49:48)); f.Flush(true);
        }
        try {
            if(File.Exists(dst))File.Replace(tmp,dst,null);
            else File.Move(tmp,dst);
        } finally { if(File.Exists(tmp))File.Delete(tmp); }
    }
    static bool ObsOpen() {
        var list=Process.GetProcessesByName("obs64");
        foreach(var item in list)item.Dispose();
        return list.Length!=0;
    }
    static string CheckSystem() {
        string file=Path.Combine(ObsDir,"obs.dll");
        if(!File.Exists(file) || !File.Exists(Path.Combine(ObsDir,"obs64.exe")))
            return "기본 폴더에서 OBS를 찾지 못했습니다. 이 베타는 Windows용 OBS Studio 32.2.2 일반 설치판을 지원합니다.";
        if(FileVersionInfo.GetVersionInfo(file).ProductVersion!="32.2.2")
            return "현재 OBS 버전은 "+FileVersionInfo.GetVersionInfo(file).ProductVersion+"입니다. 이번 베타는 32.2.2에서만 검증했습니다. OBS는 그대로 둡니다.";
        if(ObsOpen())return "OBS가 실행 중입니다. 녹화와 방송을 마치고 OBS에서 ‘파일 → 종료’를 누른 뒤 다시 확인하세요.";
        return "";
    }
    static void MachineSetup() {
        string warning=CheckSystem();if(warning!="")throw new IOException(warning);
        if(Elevated()) Install(Root);
        else {
            var psi=new ProcessStartInfo(Application.ExecutablePath,"--install-obs"){Verb="runas",UseShellExecute=true};
            using(var proc=Process.Start(psi)){
                proc.WaitForExit();
                if(proc.ExitCode!=0)throw new IOException("설치가 끝나지 않았습니다. OBS를 닫고 다시 시도하세요.");
            }
        }
        Request(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData));
    }
    static int Teach() {
        string app=Path.Combine(Root,@"obs-studio\plugins\typing-privacy\bin\64bit\TypeForge-Keyboard-0140B2.exe");
        using(var guard=File.Open(app,FileMode.Open,FileAccess.Read,FileShare.Read)) {
            if(Digest(File.ReadAllBytes(app))!=Integrity.Keyboard)
                throw new IOException("학습 프로그램이 변경됐습니다. 원래 설치 파일로 다시 설치하세요.");
            using(var proc=Process.Start(new ProcessStartInfo(app,"--guided"){UseShellExecute=false,WorkingDirectory=Path.GetDirectoryName(app)})){
                proc.WaitForExit();return proc.ExitCode;
            }
        }
    }
    static void OpenObs() {
        if(!ObsOpen())Process.Start(new ProcessStartInfo(Path.Combine(ObsDir,"obs64.exe")){WorkingDirectory=ObsDir,UseShellExecute=false});
    }
    sealed class Guide : Form {
        static Color ink=Color.FromArgb(22,45,49), muted=Color.FromArgb(67,89,96), green=Color.FromArgb(0,101,89);
        static Color mint=Color.FromArgb(223,246,235), pale=Color.FromArgb(239,245,245);
        readonly Label[] tabs=new Label[3];
        Label heading,lead,boxTitle,boxText,caption;
        Panel box;
        Button next,other;
        CheckBox direct;
        int step;
        int learned;
        bool preview,waiting;
        string warning;
        Font Face(int px,bool bold=false) {return new Font("Malgun Gothic",px,bold?FontStyle.Bold:FontStyle.Regular,GraphicsUnit.Pixel);}
        Label AddLabel(Control host,string s,int x,int y,int w,int h,int px,Color c,bool bold=false) {
            var l=new Label{Text=s,Font=Face(px,bold),ForeColor=c,AutoSize=false,BackColor=Color.Transparent,UseMnemonic=false};
            l.SetBounds(x,y,w,h);host.Controls.Add(l);return l;
        }
        Button ActionButton(bool primary,int x,int w) {
            var b=new Button{FlatStyle=FlatStyle.Flat,BackColor=primary?green:pale,ForeColor=primary?Color.White:ink,Font=Face(16,true),UseVisualStyleBackColor=false,Cursor=Cursors.Hand};
            b.FlatAppearance.BorderSize=0;b.SetBounds(x,454,w,47);Controls.Add(b);return b;
        }
        public Guide(bool testing) {
            preview=testing;
            Text=Title;StartPosition=FormStartPosition.CenterScreen;
            AutoScaleMode=AutoScaleMode.None;FormBorderStyle=FormBorderStyle.FixedDialog;
            MaximizeBox=false;MinimizeBox=true;BackColor=Color.White;ClientSize=new Size(654,530);
            var header=new Panel{BackColor=ink};header.SetBounds(0,0,654,56);Controls.Add(header);
            AddLabel(header,"TypeForge    /    OBS Studio",28,15,400,32,17,Color.White,true);
            AddLabel(header,"0.14.0   BETA  2",485,18,139,25,13,Color.FromArgb(166,237,206),true).TextAlign=ContentAlignment.TopRight;
            for(int i=0;i<3;i++){
                tabs[i]=AddLabel(this,new[]{"1   설치","2   내 키보드 학습","3   OBS 적용"}[i],28+i*201,77,195,36,14,ink,true);
                tabs[i].TextAlign=ContentAlignment.MiddleCenter;
            }
            heading=AddLabel(this,"",26,134,604,43,26,ink,true);
            lead=AddLabel(this,"",28,185,600,53,16,muted);
            box=new Panel{BackColor=pale};box.SetBounds(28,247,598,127);Controls.Add(box);
            boxTitle=AddLabel(box,"",17,14,563,30,16,ink,true);
            boxText=AddLabel(box,"",17,48,563,74,15,muted);
            direct=new CheckBox{Text="입력 시각 직접 연동을 켜고 이 PC에서 기억하기",ForeColor=green,Font=Face(16,true),BackColor=pale,AutoSize=false,UseVisualStyleBackColor=false};
            direct.SetBounds(17,10,560,34);box.Controls.Add(direct);
            caption=AddLabel(this,"",28,388,600,57,14,muted);
            other=ActionButton(false,28,201);
            next=ActionButton(true,254,372);
            AcceptButton=next;next.Click+=delegate{Go(false);};other.Click+=delegate{Go(true);};
            FormClosing+=delegate(object sender,FormClosingEventArgs e){if(waiting)e.Cancel=true;};
            direct.Checked=!testing && ReadConsent();
            PaintStep(0);
        }
        void PaintStep(int n){
            step=n;
            for(int i=0;i<3;i++) {
                tabs[i].BackColor=i==step?green:i<step?mint:pale;
                tabs[i].ForeColor=i==step?Color.White:i<step?green:muted;
            }
            bool final=n==2;
            direct.Visible=final;boxTitle.Visible=!final;
            caption.ForeColor=muted;
            if(n==0){
                warning=preview?"":CheckSystem();
                heading.Text="방송용 마이크에 TypeForge 설치하기";
                lead.Text="타건음은 줄이고 비슷한 위장음을 섞습니다. 목소리가 조금 달라질 수 있어요.\n설치 후 약 2분 동안 내 키보드 소리를 학습합니다.";
                boxTitle.Text=warning==""?"OBS Studio 32.2.2  ·  설치 준비 완료":"설치 전에 확인해 주세요";
                boxText.Text=warning==""?"설치 중 Windows가 허용 여부를 물을 수 있습니다.\n이전에 사용한 플러그인은 확인 후 백업합니다.\nWindows 기본 마이크와 디스코드 설정은 그대로 둡니다.":warning;
                caption.Text="기존 마이크에만 적용합니다. 이 단계에서는 마이크를 켜지 않습니다.";
                other.Text="닫기";next.Text=warning==""?"설치하고 다음으로":"다시 확인";
            } else if(n==1){
                heading.Text="설치 완료! 내 키보드 소리를 알려 주세요";
                lead.Text="방송에서 쓰는 마이크를 고르고 음악을 꺼 주세요.\n학습 창에서 ‘등록 시작’을 눌러야 마이크가 켜집니다.";
                boxTitle.Text="약 2분 동안 이렇게 해 주세요";
                boxText.Text="1.  처음 3초는 말하지 말고 키보드에서 손을 떼세요.\n2.  신호가 뜨면 예문을 조용히 반복해서 입력하세요. 오타도 괜찮아요.\n3.  학습이 끝나면 위장음을 확인하고 ‘저장 및 완료’를 누르세요.";
                caption.Text="학습한 AI와 음색 특징은 Windows 계정에 암호화해 저장합니다.\n이미 등록했다면 기존 설정을 사용할 수 있어요. 키 이름과 원음은 저장하지 않습니다.";
                next.Text="학습 창 열기";other.Text="학습 건너뛰기";
            } else {
                heading.Text=learned==10?"학습 완료! 이제 OBS를 열어 보세요":learned==11?"개인화 AI를 저장했습니다":"이제 OBS에서 마이크를 확인하세요";
                lead.Text="마이크가 하나면 OBS를 열 때 자동으로 적용합니다. 여러 개면 사용할 마이크를\n골라 주세요. 기존 필터가 있다면 설정을 유지합니다.";
                boxText.Text="체크하면 OBS의 자동 모드에서 다른 앱의 키 누름에도 위장음을 냅니다.\n입력한 글자와 시각은 저장하지 않습니다. 간격은 일부 들릴 수 있어요.\n마이크 필터에서 언제든 끌 수 있습니다. 체크하지 않으면 소리로 감지합니다.";
                caption.Text=(learned==11?"음색은 다음 학습에서 이어서 등록할 수 있어요. ":learned==10?"":"학습은 마이크 필터에서 다시 할 수 있어요. ")+"방송 전 짧게 녹화해 보세요.\n필터가 없으면 OBS의 ‘도구 → TypeForge · 마이크에 적용’을 누르세요.";
                other.Text="설정 저장하고 닫기";next.Text="설정 저장하고 OBS 열기";
            }
        }
        void Go(bool alternate) {
            if(waiting || preview)return;
            if(step==0 && alternate){Close();return;}
            if(step==0 && warning!=""){PaintStep(0);return;}
            if(step==1 && alternate){learned=0;PaintStep(2);return;}
            if(step==2){
                try{
                    WriteConsent(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),direct.Checked);
                    if(ReadConsent()!=direct.Checked)throw new IOException("선택한 연동 설정을 저장할 수 없습니다.");
                    if(!alternate)OpenObs();
                    Close();
                }catch(Exception e){MessageBox.Show(this,e.Message,Title,MessageBoxButtons.OK,MessageBoxIcon.Warning);}
                return;
            }
            waiting=true;next.Enabled=other.Enabled=false;ControlBox=false;
            int at=step;
            if(at==0){next.Text="설치하는 중…";caption.Text="Windows의 권한 확인 창이 열리면 내용을 확인해 주세요.";}
            else Hide();
            var bg=new System.ComponentModel.BackgroundWorker();
            bg.DoWork+=delegate(object sender,System.ComponentModel.DoWorkEventArgs e){
                if(at==0)MachineSetup();else e.Result=Teach();
            };
            bg.RunWorkerCompleted+=delegate(object sender,System.ComponentModel.RunWorkerCompletedEventArgs e){
                waiting=false;ControlBox=true;next.Enabled=other.Enabled=true;
                if(at==1){Show();Activate();}
                if(e.Error!=null){
                    PaintStep(at);
                    var err=e.Error as System.ComponentModel.Win32Exception;
                    caption.ForeColor=Color.Maroon;
                    caption.Text=err!=null && err.NativeErrorCode==1223?"설치를 취소했습니다. 준비되면 다시 눌러 주세요.":e.Error.Message;
                    MessageBox.Show(this,caption.Text,Title,MessageBoxButtons.OK,MessageBoxIcon.Warning);
                } else if(at==0)PaintStep(1);
                else {
                    learned=(int)e.Result;
                    if(learned==10 || learned==11 || learned==12)PaintStep(2);
                    else {PaintStep(1);caption.Text="학습을 저장하지 않았습니다. 다시 열거나 이번에는 건너뛰어도 됩니다.";}
                }
                bg.Dispose();
            };
            bg.RunWorkerAsync();
        }
        public void CheckUI(string dir) {
            for(int i=0;i<3;i++){
                if(i==2)learned=10;
                PaintStep(i);

                using(var img=new Bitmap(ClientSize.Width,ClientSize.Height)){
                    using(var panel=new Panel()){
                        panel.Size=ClientSize;
                        while(Controls.Count>0)panel.Controls.Add(Controls[0]);
                        panel.CreateControl();
                        if(direct.Checked || (i==2)!=direct.Visible)throw new Exception("Unexpected opt-in state");
                        panel.DrawToBitmap(img,panel.ClientRectangle);
                        img.Save(Path.Combine(dir,"step-"+i+".png"),System.Drawing.Imaging.ImageFormat.Png);
                        while(panel.Controls.Count>0)Controls.Add(panel.Controls[0]);
                    }
                }
            }
        }
    }
    [STAThread] static int Main(string[] args) {
        bool test=args.Length==1 && args[0]=="--self-test";
        try {
            if(test){
                int n=Test();if(n!=0)return n;
                var root=Path.Combine(Environment.CurrentDirectory,"consent-"+Path.GetRandomFileName());
                Directory.CreateDirectory(root);
                Application.EnableVisualStyles();
                using(var form=new Guide(true))form.CheckUI(root);
                WriteConsent(root,true);
                var f=Path.Combine(root,@"TypingPrivacy\obs-timing-v1.dat");
                if(File.ReadAllText(f)!="1")return 13;
                WriteConsent(root,false);if(File.ReadAllText(f)!="0")return 14;
                return 0;
            }
            if(args.Length==1 && args[0]=="--install-obs"){
                if(!Elevated())return 2;
                string s=CheckSystem(); if(s!="")throw new IOException(s);
                Install(Root);return 0;
            }
            if(args.Length!=0)return 1;
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            using(var window=new Guide(false))Application.Run(window);
            return 0;
        }catch(Exception e){
            if(!test)MessageBox.Show(e.Message,Title,MessageBoxButtons.OK,MessageBoxIcon.Warning);
            return 1;
        }
    }
}

