/* Files and folders through Symbian's file server. Prints the same lines on
 * Symbian and on Linux with epoc.c. It leaves nothing behind but what was there. */
#include <e32base.h>
#include <e32std.h>
#include <e32svr.h>
#include <f32file.h>

_LIT(KRoot, "C:\\ngtest\\");

static RFs *fs;

static void Say(const char *aWhat, TInt a = 0, TInt b = 0, TInt c = 0)
{
    TPtrC8 p((const TUint8 *)aWhat);
    TBuf<60> t;
    t.Copy(p);
    RDebug::Print(_L("%S: %d %d %d"), &t, a, b, c);
}
static void Text(const char *aWhat, const TDesC &aText, TInt a = 0)
{
    TPtrC8 p((const TUint8 *)aWhat);
    TBuf<60> t;
    TBuf<200> u(aText.Left(200));
    t.Copy(p);
    RDebug::Print(_L("%S: \"%S\" %d"), &t, &u, a);
}
static TInt Position(RFile &f)
{
    TInt p = 0;
    TInt r = f.Seek(ESeekCurrent, p);
    return r ? r : p;
}
static TInt Size(RFile &f)
{
    TInt n = -99;
    TInt r = f.Size(n);
    return r ? r : n;
}

static void Make(const TDesC &aName, TInt aSize)
{
    RFile f;
    TBuf8<100> b;
    b.Fill('x', aSize);
    TInt r = f.Replace(*fs, aName, EFileWrite);
    if (r) {
        Text("cannot make", aName, r);
        return;
    }
    f.Write(b);
    f.Close();
}

static void Paths()
{
    TFileName n;
    TInt r = fs->SessionPath(n);
    Text("session path", n, r);
    Say("folder", fs->MkDir(_L("C:\\ngtest\\")), fs->MkDir(_L("C:\\ngtest\\")), fs->MkDir(_L("C:\\ngtest\\a\\b\\")));
    Say("folder without the end", fs->MkDir(_L("C:\\ngtest\\file")));
    Say("all folders", fs->MkDirAll(_L("C:\\ngtest\\a\\b\\c\\")), fs->MkDirAll(_L("C:\\ngtest\\a\\b\\c\\")), fs->MkDirAll(_L("C:\\ngtest\\a\\d\\x")));
    Say("other drives", fs->MkDir(_L("Q:\\x\\")), fs->MkDir(_L("Z:\\x\\")), fs->MkDir(_L("1:\\x\\")));
    r = fs->SetSessionPath(KRoot);
    fs->SessionPath(n);
    Text("new session path", n, r);
    r = fs->SetSessionPath(_L("C:\\nothere\\"));
    fs->SessionPath(n);
    Text("one that is not there", n, r);
    r = fs->SetSessionPath(_L("ngtest"));
    fs->SessionPath(n);
    Text("a bad one", n, r);
    fs->SetSessionPath(KRoot);
    {
        RFs later;
        TFileName was;
        fs->DefaultPath(was);
        Text("default path", was);
        r = fs->SetDefaultPath(KRoot);
        fs->SessionPath(n);
        Text("session path after a new default", n, r);
        fs->SetSessionPath(_L("C:\\"));
        fs->DefaultPath(n);
        Text("default path after a new session path", n);
        later.Connect();
        later.SessionPath(n);
        Text("session path of a later session", n);
        later.Close();
        r = fs->SetDefaultPath(was);
        fs->DefaultPath(n);
        Text("default path again", n, r);
        fs->SetSessionPath(KRoot);
    }

    static const char *const names[] = { "file.txt", "a\\file.txt", "\\file", "D:file", "C:\\x\\y.z", "", "*.*", "a?b", "a<b", "a/b", "a:b", "..\\x", ".", "a.", "a b", "x\\\\y", "C:", "C:\\", "\\\\", "a|b", "a\"b", ".x", "a.b.c" };
    for (TUint i = 0; i < sizeof names / sizeof names[0]; i++) {
        TParse p;
        TBuf<40> t;
        t.Copy(TPtrC8((const TUint8 *)names[i]));
        r = fs->Parse(t, p);
        TPtrC full(p.FullName());
        if (r) {
            full.Set(_L("-"));
        }
        Text(names[i], full, r);
        Say("  valid", fs->IsValidName(t));
        if (!r) {
            Say("  parts", p.Drive().Length() * 100 + p.Path().Length(), p.Name().Length(), p.Ext().Length());
            Say("  there", p.DrivePresent() * 1000 + p.PathPresent() * 100 + p.NamePresent() * 10 + p.ExtPresent(), p.IsRoot(), p.IsWild() * 10000 + p.IsNameWild() * 1000 + p.IsExtWild() * 100 + p.IsKMatchOne() * 10 + p.IsKMatchAny());
        }
    }
    TParse p;
    _LIT(KRelated, "D:\\r\\rel.ext");
    r = fs->Parse(_L("name"), KRelated, p);
    Text("with a related one", p.FullName(), r);
}

static void Contents()
{
    RFile f, g;
    TBuf8<40> b;
    TBuf<40> w;
    TInt p, r;

    Say("open what is not there", f.Open(*fs, _L("none.txt"), EFileRead), f.Open(*fs, _L("C:\\ngtest\\none\\none.txt"), EFileRead), f.Open(*fs, _L("Q:\\none.txt"), EFileRead));
    Say("open a folder", f.Open(*fs, _L("a"), EFileRead), f.Open(*fs, _L("C:\\ngtest\\a\\"), EFileRead), f.Open(*fs, _L("a*"), EFileRead));
    Say("open without a name", f.Open(*fs, _L(""), EFileRead), f.Create(*fs, _L("a<b"), EFileWrite), f.Create(*fs, _L("C:\\ngtest\\none\\x"), EFileWrite));
    r = f.Create(*fs, _L("One.txt"), EFileWrite);
    Say("create", r, Size(f), Position(f));
    Say("write", f.Write(_L8("0123456789")), Size(f), Position(f));
    Say("write a part", f.Write(_L8("abcdef"), 3), Size(f), Position(f));
    Say("write in the middle", f.Write(2, _L8("XY")), Size(f), Position(f));
    Say("write past the end", f.Write(20, _L8("Z")), Size(f), Position(f));
    p = 0;
    r = f.Seek(ESeekStart, p);
    Say("seek", r, p);
    r = f.Read(b);
    Say("read", r, b.Length(), Position(f));
    w.Copy(b.Left(13));
    Text("it says", w);
    r = f.Read(b);
    Say("read at the end", r, b.Length(), Position(f));
    r = f.Read(4, b, 3);
    w.Copy(b);
    Text("read three", w, r);
    r = f.Read(100, b);
    Say("read past the end", r, b.Length(), Position(f));
    p = f.Read(0, b, 60);
    Say("more than there is room for", p, b.Length(), Position(f));
    p = f.Read(b, 0);
    Say("nothing", p, b.Length(), f.Write(_L8("")));
    p = -3;
    r = f.Seek(ESeekEnd, p);
    Say("seek from the end", r, p, Position(f));
    p = 5;
    r = f.Seek(ESeekEnd, p);
    Say("seek after the end", r, p, Position(f));
    p = -100;
    r = f.Seek(ESeekCurrent, p);
    Say("seek before the start", r, p, Position(f));
    p = 1000;
    r = f.Seek(ESeekStart, p);
    Say("seek far", r, p, Position(f));
    p = -1;
    r = f.Seek(ESeekStart, p);
    Say("seek to -1", r, p, Position(f));
    p = 0;
    r = f.Seek(ESeekAddress, p);
    Say("seek for an address", r);
    Say("shorter", f.SetSize(5), Size(f), Position(f));
    Say("longer", f.SetSize(50), Size(f), Position(f));
    Say("flush", f.Flush());
    TRequestStatus s;
    f.Read(0, b, 4, s);
    User::WaitForRequest(s);
    w.Copy(b);
    Text("read later", w, s.Int());
    f.Write(0, _L8("late"), s);
    User::WaitForRequest(s);
    Say("write later", s.Int(), Size(f), Position(f));

    Say("open again", g.Open(*fs, _L("One.txt"), EFileRead), g.Open(*fs, _L("One.txt"), EFileShareAny), g.Open(*fs, _L("One.txt"), EFileShareReadersOnly));
    Say("while open", fs->Delete(_L("One.txt")), fs->Rename(_L("One.txt"), _L("Two.txt")), g.Replace(*fs, _L("One.txt"), EFileWrite));
    f.Close();
    Say("create it again", f.Create(*fs, _L("ONE.TXT"), EFileWrite));
    Say("two readers", f.Open(*fs, _L("one.txt"), EFileShareReadersOnly), g.Open(*fs, _L("one.txt"), EFileShareReadersOnly), Size(g));
    Say("write to one for reading", f.Write(_L8("no")), f.SetSize(1));
    Say("flush one for reading", f.Flush());
    g.Close();
    Say("another way", g.Open(*fs, _L("one.txt"), EFileShareAny), g.Open(*fs, _L("one.txt"), EFileShareExclusive), g.Open(*fs, _L("one.txt"), EFileShareReadersOnly | EFileWrite));
    f.Close();
    g.Close();
    r = f.Open(*fs, _L("one.txt"), EFileRead);
    Say("flush it, exclusive", r, f.Flush());
    f.Close();
    r = f.Open(*fs, _L("one.txt"), EFileShareAny);
    Say("flush it, for all", r, f.Flush());
    f.Close();
    Say("any and any", f.Open(*fs, _L("one.txt"), EFileShareAny | EFileWrite), g.Open(*fs, _L("one.txt"), EFileShareAny | EFileWrite));
    f.Write(0, _L8("from f"));
    r = g.Read(0, b, 6);
    w.Copy(b);
    Text("the other sees", w, r);
    Say("rename an open one", g.Rename(_L("x.txt")));
    g.Close();
    Say("rename by the file", f.Rename(_L("Three.txt")), f.Rename(_L("a")));
    f.Close();
    Say("  an exclusive one", f.Open(*fs, _L("one.txt"), EFileWrite), f.Rename(_L("Four.txt")), f.Rename(_L("a")));
    f.Write(_L8("4"));
    f.Close();
    Say("  back", fs->Rename(_L("Four.txt"), _L("One.txt")), fs->Rename(_L("Four.txt"), _L("One.txt")));
    Say("replace", f.Replace(*fs, _L("Three.txt"), EFileWrite), Size(f));
    f.Close();
    TFileName n;
    r = f.Temp(*fs, _L("C:\\ngtest\\a\\"), n, EFileWrite);
    Text("temporary", n.Left(12), r);
    Say("  its name", n.Length());
    f.Close();
    Say("  gone", fs->Delete(n));
}

static void Show(const TEntry &e)
{
    RDebug::Print(_L("  %S: %x %d"), &e.iName, e.iAtt, e.IsDir() ? 0 : e.iSize); /* a folder's depends on the drive */
}

static void List(const char *aWhat, const TDesC &aName, TUint aMask, TUint aKey)
{
    CDir *d = 0;
    TInt r = fs->GetDir(aName, aMask, aKey, d);
    Say(aWhat, r, d ? d->Count() : -1);
    for (TInt i = 0; d && i < d->Count(); i++) {
        Show((*d)[i]);
    }
    delete d;
}

static void Folders()
{
    RDir d;
    TEntry e;
    TBuf8<20> b;
    TInt r, i, n;

    Make(_L("bb.txt"), 30);
    Make(_L("Aa long name.dat"), 20);
    Make(_L("c"), 10);
    Make(_L("hidden.txt"), 5);
    Say("attributes", fs->SetAtt(_L("hidden.txt"), KEntryAttHidden, 0), fs->SetAtt(_L("bb.txt"), KEntryAttReadOnly, KEntryAttArchive), fs->SetAtt(_L("none"), 1, 0));
    List("all files", _L("*"), KEntryAttNormal, ESortByName);
    List("folders too", _L("*.*"), KEntryAttDir, ESortByName | EDirsFirst);
    List("everything", _L(""), KEntryAttMaskSupported, ESortByName | EDescending);
    List("text", _L("*.TXT"), KEntryAttMatchMask, ESortByName);
    List("one letter", _L("?"), KEntryAttMatchMask, ESortByName);
    List("only folders", _L("*"), KEntryAttMatchExclusive | KEntryAttDir, ESortByName);
    List("not hidden", _L("*"), KEntryAttMatchExclude | KEntryAttHidden, ESortByName);
    List("a folder's name", _L("a"), KEntryAttDir, ESortByName);
    List("in it", _L("C:\\ngtest\\a\\"), KEntryAttDir, ESortByName);
    List("none", _L("*.none"), KEntryAttDir, ESortByName);
    List("no such folder", _L("C:\\ngtest\\none\\"), KEntryAttDir, ESortByName);
    List("no such drive", _L("Q:\\"), KEntryAttDir, ESortByName);

    TBuf<40> name;
    fs->MkDir(_L("C:\\ngtest\\many\\"));
    for (i = 0; i < 50; i++) {
        name.Format(_L("C:\\ngtest\\many\\file %d.txt"), i);
        Make(name, i);
    }
    r = d.Open(*fs, _L("C:\\ngtest\\many\\*.txt"), KEntryAttNormal);
    Say("many", r);
    TEntryArray *a = new TEntryArray;
    n = 0;
    do {
        r = d.Read(*a);
        TInt sum = 0;
        for (i = 0; i < a->Count(); i++) {
            sum += (*a)[i].iSize;
        }
        /* In iBuf: how long it is */
        Say("  a part", r, a->Count(), sum);
        Say("  bytes", *((TInt *)a + 3) & 0xfffffff);
        n += a->Count();
    } while (!r);
    Say("  together", n, d.Read(e));
    delete a;
    d.Close();
    d.Open(*fs, _L("C:\\ngtest\\many\\*7.txt"), KEntryAttNormal);
    n = 0;
    while ((r = d.Read(e)) == 0) {
        n += e.iSize;
    }
    Say("one by one", r, n);
    d.Close();
    Say("not empty", fs->RmDir(_L("C:\\ngtest\\many\\")), fs->Delete(_L("many")), fs->RmDir(_L("C:\\ngtest\\none\\")));
    CFileMan *m = CFileMan::NewL(*fs);
    Say("many deleted", m->Delete(_L("C:\\ngtest\\many\\*.txt")), fs->RmDir(_L("C:\\ngtest\\many\\")));
    Say("copied", m->Copy(_L("c"), _L("C:\\ngtest\\a\\copy")), m->Copy(_L("c"), _L("C:\\ngtest\\a\\copy"), 0));
    delete m;
    b.Zero();
    r = fs->ReadFileSection(_L("C:\\ngtest\\c"), 2, b, 5);
    Say("a section", r, b.Length());
    Say("open files", fs->IsFileOpen(_L("c"), n), n);
    List("the copy", _L("C:\\ngtest\\a\\"), KEntryAttNormal, ESortByName);
    fs->Delete(_L("C:\\ngtest\\a\\copy"));
}

static void Entries()
{
    TEntry e;
    TUint att = 99;
    TInt r;
    RFile f;

    r = fs->Entry(_L("bb.txt"), e);
    Say("entry", r);
    Show(e);
    r = fs->Entry(_L("BB.TXT"), e);
    Show(e);
    r = fs->Entry(_L("a"), e);
    Say("a folder's", r);
    Show(e);
    Say("others", fs->Entry(_L("C:\\ngtest\\a\\"), e), fs->Entry(_L("none"), e), fs->Entry(_L("C:\\ngtest\\none\\none"), e));
    Say("the root's", fs->Entry(_L("C:\\"), e), fs->Entry(_L("b*"), e));
    Say("read only", f.Open(*fs, _L("bb.txt"), EFileWrite), fs->Delete(_L("bb.txt")), f.Replace(*fs, _L("bb.txt"), EFileWrite));
    Say("to read it", f.Open(*fs, _L("bb.txt"), EFileRead), f.Att(att), att);
    f.Close();
    r = fs->Rename(_L("bb.txt"), _L("dd.txt"));
    Say("renamed", r, fs->SetAtt(_L("dd.txt"), 0, KEntryAttReadOnly));
    TTime t(TDateTime(2004, EMarch, 5, 6, 7, 8, 0)), u;
    r = fs->SetModified(_L("c"), t);
    fs->Modified(_L("c"), u);
    TDateTime v = u.DateTime();
    Say("time", r, v.Year() * 10000 + v.Month() * 100 + v.Day(), v.Hour() * 10000 + v.Minute() * 100 + v.Second());
    f.Open(*fs, _L("c"), EFileWrite);
    r = f.SetModified(TTime(TDateTime(2005, EJune, 1, 2, 3, 4, 0)));
    f.Modified(u);
    v = u.DateTime();
    Say("  by the file", r, v.Year() * 10000 + v.Month() * 100 + v.Day(), v.Hour() * 10000 + v.Minute() * 100 + v.Second());
    Say("  set all", f.Set(t, KEntryAttHidden, KEntryAttArchive), f.Att(att), att);
    f.Close();
    fs->Entry(_L("c"), e);
    v = e.iModified.DateTime();
    Say("  its entry", e.iAtt, v.Year() * 10000 + v.Month() * 100 + v.Day(), v.Hour() * 10000 + v.Minute() * 100 + v.Second());

    Say("rename", fs->Rename(_L("dd.txt"), _L("c")), fs->Rename(_L("none"), _L("x")), fs->Rename(_L("dd.txt"), _L("C:\\ngtest\\none\\x")));
    Say("rename to a folder", fs->Rename(_L("dd.txt"), _L("C:\\ngtest\\a\\ee.txt")), fs->Rename(_L("C:\\ngtest\\a\\ee.txt"), _L("dd.txt")), fs->Rename(_L("dd.txt"), _L("DD.txt")));
    Say("rename a folder", fs->Rename(_L("C:\\ngtest\\a\\d"), _L("C:\\ngtest\\a\\e")), fs->Rename(_L("C:\\ngtest\\a\\e\\"), _L("C:\\ngtest\\a\\f\\")), fs->Rename(_L("a"), _L("C:\\ngtest\\a\\b\\a")));
    Say("replace", fs->Replace(_L("dd.txt"), _L("c")), fs->Replace(_L("none"), _L("c")), fs->Replace(_L("c"), _L("a")));
    fs->Entry(_L("c"), e);
    Show(e);
    Say("delete", fs->Delete(_L("none")), fs->Delete(_L("C:\\ngtest\\none\\none")), fs->Delete(_L("a")));
}

static void Drives()
{
    TDriveList l;
    TDriveInfo i;
    TVolumeInfo v;
    TInt r = fs->DriveList(l);
    Say("drives", r, l.Length(), l['C' - 'A'] != 0);
    r = fs->Drive(i, EDriveC);
    Say("C:", r, i.iType);
    Say("  attributes", i.iDriveAtt, i.iMediaAtt);
    static const char others[] = "DEZ";
    for (const char *o = others; *o; o++) {
        r = fs->Drive(i, *o - 'A');
        Say("another drive", *o, r, i.iType);
        Say("  attributes", i.iDriveAtt, i.iMediaAtt, l[*o - 'A']);
    }
    r = fs->Drive(i, EDriveQ);
    Say("Q:", r, i.iType, i.iDriveAtt);
    r = fs->Volume(v, EDriveC);
    Say("the volume", r, v.iFree > TInt64(0), v.iSize > v.iFree);
    Say("no volume", fs->Volume(v, EDriveQ), fs->Volume(v));
    TFindFile find(*fs);
    r = find.FindByDir(_L("hidden.txt"), _L("\\ngtest\\"));
    Text("found", find.File(), r);
    Say("  only once", find.Find());
    Say("in the ROM", fs->IsFileInRom(_L("c")) != 0);
}

static void After()
{
    RFs other;
    RFile f;
    TFileName n;
    Say("a second session", other.Connect());
    other.SessionPath(n);
    Text("  its path", n);
    Say("  shares", f.Open(other, _L("C:\\ngtest\\c"), EFileWrite), fs->Delete(_L("c")));
    other.Close();
    Say("  after it", fs->Delete(_L("c")));
    CFileMan *m = CFileMan::NewL(*fs);
    fs->SetSessionPath(_L("C:\\"));
    Say("away with it", m->RmDir(_L("C:\\ngtest\\")), fs->MkDir(KRoot), fs->RmDir(KRoot));
    delete m;
}

static void Matches()
{
    static const TText8 *const texts[] = { _S8("hidden.txt"), _S8("a.b.txt"), _S8("") };
    static const TText8 *const wild[] = { _S8("*"), _S8("*.txt"), _S8("*.TXT"), _S8("?id*"), _S8("*d*"), _S8("*?.t"), _S8("hidden.txt"), _S8("hidden"), _S8("*e*x*"), _S8("**t"), _S8("??????????"), _S8("*.b*"), _S8("") };
    TBuf<20> t, w;
    for (TInt i = 0; i < 3; i++) {
        t.Copy(TPtrC8(texts[i]));
        for (TUint k = 0; k < sizeof wild / sizeof wild[0]; k++) {
            w.Copy(TPtrC8(wild[k]));
            Say("match", t.Match(w), t.MatchF(w), k);
        }
    }
}

static void WorkL()
{
    CFileMan *m = CFileMan::NewL(*fs);
    m->RmDir(KRoot); /* if it was stopped before */
    delete m;
    Paths();
    Matches();
    Contents();
    Folders();
    Entries();
    Drives();
    After();
}

int main(int, char **)
{
    fs = new RFs;
    Say("connect", fs->Connect());
    CTrapCleanup *c = CTrapCleanup::New();
    TRAPD(error, WorkL());
    Say("left with", error);
    delete c;
    fs->Close();
    RDebug::Print(_L("end"));
    return 0;
}
