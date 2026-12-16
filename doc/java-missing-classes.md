# EL71 Java classes absent from FW89

The EL71 v45 comparison found **632 named classes absent from FW89**.
No eligible suite in the sample referenced one of these classes without
also supplying it. This is a static class-name check. The sample excludes
`bsReader`.

## Impact on the tested applications

| Input | What the class files reference |
| --- | --- |
| 96 readable JARs from the 231-entry game list | No external reference to the 632 names below. The unreadable or unavailable entries are untested. |
| 57 unpacked application trees | `ESC.jar`, `ESC (1).jar` and `ESC (2).jar` reference `java.security.MessageDigest`. These are three copies or variants of one title. |
| `Wolf5.jar` in the unpacked sample | Supplies 38 of the listed names itself. They are absent from FW89 but available to that suite. |

**MessageDigest** was the only external gap in the initial scan.
FW89 now provides the EL71 methods `getInstance(String)`,
`update(byte[], int, int)`, `digest(byte[], int, int)` and `reset()`,
along with `GeneralSecurityException`, `NoSuchAlgorithmException` and
`DigestException`. The CLDC class uses Mbed TLS through a native method.
Each Java instance holds its own state. Supported names are SHA, SHA-1,
SHA1, SHA-256 and SHA256, ignoring case. Other names raise
`NoSuchAlgorithmException`. The class references alone do not tell us
which algorithm ESC requests or whether the application runs successfully.

The separate Siemens SATSA `MessageDigest` below has a different package
and remains absent. The Java provider does not change TLS policy.

The [narrower member audit](java-siemens-api.md#el71-signature-audit)
checked `javax.*` and `com.siemens.mp.*`. It did not cover `java.security`.
The wider check here compares constant-pool class references with class
definitions supplied by the same suite and by FW89. It does not execute
each call, resolve reflective strings or prove that every method works.
The reference counts are for this sample only. Files excluded from the
[corpus](java.md#games) remain excluded from compatibility priorities.

## What was compared

Snapshot after adding the digest API on 2026-12-16. Use
[phoneme-class-extractor](https://github.com/siemens-mobile-hacks/phoneme-class-extractor)
revision `179e22e2` in a local checkout with the owner's EL71 v45 image.
Only declarations and class names are needed. Keep all generated files
under the worktree's ignored `tmp/` directory.

| EL71 inventory | Count |
| --- | ---: |
| Names also supplied by FW89 | 268 |
| Java, Java ME, XML and related packages missing | 81 |
| Siemens packages missing outside `com.siemens.mp.app` | 255 |
| Sun runtime and provider classes missing | 35 |
| Siemens application classes missing under `com.siemens.mp.app` | 261 |
| Unresolved extractor placeholders | 202 |
| Total extracted entries | 1,102 |

The 202 `unknown/Class<number>` entries have no reliable binary name.
They cannot be matched by name or treated as 202 separate API requests.
The two FW89 archives together contain 386 distinct class names, including
118 absent under that name from the EL71 extraction. FW89's built-in
classes gave the same comparison for the regular and compact debug and
release builds.

To repeat after building the firmware, set `EXTRACTOR` to the local checkout
and run from the FW89 root.

```sh
python3 "$EXTRACTOR/phoneme_rom_extract.py" "$FW89_FULLFLASH_EL71" \
  --all --no-recover-bodies -o tmp/api-el71
python3 - <<'PYTHON'
from pathlib import Path
from zipfile import ZipFile

root = Path('tmp/api-el71')
stock = {p.relative_to(root).as_posix() for p in root.rglob('*.class')}
built = set()
for path in ('build/midp20/midp20.jar',
             'build/sgold2-240x320-debug/phoneme/src/cldc/build/classes.zip'):
    with ZipFile(path) as z:
        built.update(n for n in z.namelist() if n.endswith('.class'))
missing = sorted(n for n in stock - built if not n.startswith('unknown/'))
print(len(stock), len(built), len(stock & built), len(missing))
for name in missing:
    print(name[:-6].replace('/', '.'))
PYTHON
```

## Checking a suite against the list

To repeat the dependency check, set `GAMES_CSV` to a corpus CSV with a
`path` column and `MIDLETS` to the directory containing unpacked suites
named `*.jar`. Save the Python block above as `tmp/inventory_el71.py`
and append this code. Run `PYTHONPATH=test/emu python3 tmp/inventory_el71.py`
from the repository root. The two sets separate names supplied by the
suite from external dependencies. Unreadable inputs and empty suites
do not count as checked.

```python
import csv
import os
from zipfile import BadZipFile
from java_corpus import excluded, parse_class

absent = {n[:-6] for n in missing}

def check(paths):
    checked = skipped = 0
    for path in paths:
        if excluded(path):
            continue
        try:
            if path.is_dir():
                files = [p.read_bytes() for p in path.rglob('*.class')]
            else:
                with ZipFile(path) as jar:
                    files = [jar.read(n) for n in jar.namelist() if n.endswith('.class')]
            if not files:
                skipped += 1
                continue
            classes = [parse_class(data) for data in files]
        except (OSError, BadZipFile, ValueError, IndexError) as error:
            print('Unreadable', path, error)
            skipped += 1
            continue
        own = {c[0] for c in classes}
        refs = {r[1] for c in classes for r in c[5]}
        bundled = absent & own
        external = (absent & refs) - own
        if bundled or external:
            print(path.name, 'bundled', len(bundled), 'external', sorted(external))
        checked += 1
    print('Checked', checked, 'skipped', skipped)

with open(os.environ['GAMES_CSV'], newline='') as f:
    check(Path(row['path']) for row in csv.DictReader(f)
          if not excluded(row['path'], row.get('name', '')))
check(Path(os.environ['MIDLETS']).glob('*.jar'))
```

## Named classes by package

Join a package and a simple name with a dot. The dollar sign is part of
a nested class's binary name. Each explanation describes the current
implementation gap or the role of the stock component. Where only the
package is known, the grouping does not imply that every class was a
public API or that its behavior was recovered.

### Cryptography and certificate handling (33)

FW89 has a Java certificate interface and connection declarations. It lacks the Java key,
signature and cipher providers and the certificate error type below. The Siemens SATSA
implementation also has no matching Java provider in FW89.

**`com.siemens.mp.satsa.crypto`**

`CipherImpl`, `MessageDigest`, `PrivateKey`, `RSAAlg`, `RSAKey`, `RSAPrivateKey`,
`RSAPublicKey`, `RSASignature`, `Signature`, `SymmetricAlg`, `Util`

**`java.security`**

`InvalidAlgorithmParameterException`, `InvalidKeyException`, `Key`, `KeyException`,
`KeyFactory`, `PublicKey`, `Signature`, `SignatureException`, `SignatureImpl`

**`java.security.spec`**

`AlgorithmParameterSpec`, `EncodedKeySpec`, `InvalidKeySpecException`, `KeySpec`,
`X509EncodedKeySpec`

**`javax.crypto`**

`BadPaddingException`, `Cipher`, `IllegalBlockSizeException`, `NoSuchPaddingException`,
`ShortBufferException`

**`javax.crypto.spec`**

`IvParameterSpec`, `SecretKeySpec`

**`javax.microedition.pki`**

`CertificateException`

### Contacts, calendars and tasks (64)

FW89 exposes part of the Siemens PIM API. There is no Java address book or calendar store,
recurrence engine, category search or import/export provider. The standard JSR-75 PIM package,
Siemens extensions and backing value classes below are absent.

**`com.siemens.mp.pim`**

`ContactImpl`, `Event`, `EventImpl`, `EventList`, `FieldEmptyException`, `FieldFullException`,
`RepeatRule`, `ToDo`, `ToDoImpl`, `ToDoList`, `UnsupportedFieldException`

**`com.siemens.mp.pimimpl.dynamic`**

`Condition`, `DynamicListImpl`, `ListFilterImpl`

**`com.siemens.mp.pimimpl.manager`**

`NoteImpl`, `NoteListImpl`, `XContactImpl`, `XContactListImpl`, `XEventImpl`, `XEventListImpl`,
`XPIMImpl`, `XToDoImpl`, `XToDoListImpl`

**`com.siemens.mp.pimimpl.util`**

`ArrayElement`, `Attribute`, `BinaryValue`, `BooleanValue`, `DateValue`, `FieldInfo`,
`FieldInfoAction`, `FieldValue`, `FieldValueAction`, `IntValue`, `JDate`, `Searchable`,
`StringArrayValue`, `StringValue`, `Value`

**`com.siemens.mp.xpim`**

`DynamicList`, `ListFilter`, `Note`, `NoteList`, `XContact`, `XContactList`, `XEvent`,
`XEventList`, `XPIM`, `XPIMList`, `XToDo`, `XToDoList`

**`javax.microedition.pim`**

`Contact`, `ContactList`, `Event`, `EventList`, `FieldEmptyException`, `FieldFullException`,
`PIM`, `PIMException`, `PIMItem`, `PIMList`, `RepeatRule`, `ToDo`, `ToDoList`,
`UnsupportedFieldException`

### Location and landmarks (13)

The Java library has no JSR-179 location provider or landmark store. The standalone
coordinate, criteria and address value types are also absent and could be implemented
independently.

**`javax.microedition.location`**

`AddressInfo`, `Coordinates`, `Criteria`, `Landmark`, `LandmarkException`, `LandmarkStore`,
`Location`, `LocationException`, `LocationListener`, `LocationProvider`, `Orientation`,
`ProximityListener`, `QualifiedCoordinates`

### Localization and utilities (24)

FW89 uses its own application resources and the CLDC utility classes. It lacks this Java
resource bundle, formatting and collation layer, plus the Siemens calendar, time zone and
utility extensions.

**`com.siemens.mp.global`**

`ComparatorKey`, `ComparatorUtil`, `CustomHashtable`, `DateFormatter`, `FIFOQueue`, `Formatter`,
`HashtableEntry`, `NativeResourcesGW`, `NumberFormatter`, `ResourceException`,
`ResourceManager`, `StringComparator`, `UnsupportedLocaleException`, `Util`

**`com.siemens.mp.global.rules`**

`CollationRules`

**`com.siemens.mp.util`**

`Calendar`, `Internal`, `Properties`, `TimeZone`

**`javax.microedition.global`**

`Formatter`, `ResourceException`, `ResourceManager`, `StringComparator`,
`UnsupportedLocaleException`

### XML, SOAP and remote calls (39)

The MIDP library does not ship the SAX and JAXP parser interfaces, SOAP client, RPC data model
or RMI support. The Sun packages are the corresponding provider implementations. A parser
alone would not provide remote invocation.

**`com.sun.j2mews.xml.rpc`**

`OperationImpl`, `SOAPDecoder`, `SOAPEncoder`, `TypeConstants`, `TypedVector`

**`com.sun.ukit.jaxp`**

`Attrs`, `Input`, `Pair`, `Parser`, `ParserFactory`, `ReaderUTF16`, `ReaderUTF8`, `XMLChar`

**`java.rmi`**

`MarshalException`, `Remote`, `RemoteException`, `ServerException`

**`javax.microedition.xml.rpc`**

`ComplexType`, `Element`, `FaultDetailException`, `FaultDetailHandler`, `Operation`, `Type`

**`javax.xml.namespace`**

`QName`

**`javax.xml.parsers`**

`FactoryConfigurationError`, `ParserConfigurationException`, `SAXParser`, `SAXParserFactory`

**`javax.xml.rpc`**

`JAXRPCException`, `NamespaceConstants`, `Stub`

**`org.xml.sax`**

`Attributes`, `InputSource`, `Locator`, `SAXException`, `SAXNotRecognizedException`,
`SAXNotSupportedException`, `SAXParseException`

**`org.xml.sax.helpers`**

`DefaultHandler`

### Connections, messaging and files (60)

FW89 implements selected connection and file APIs through its own adapters. These Siemens and
Sun protocol classes are absent. Java Bluetooth transport, infrared, serial, DRM files, secure
network connections and push delivery still lack working providers. Ordinary file access and
messaging declarations do not require all the stock protocol internals.

**`com.siemens.mp.io`**

`CommConnection`, `PushRegistry`

**`com.siemens.mp.io.btl2cap`**

`L2CAPNotifier`, `Protocol`

**`com.siemens.mp.io.btspp`**

`BtsppInputStream`, `Protocol`

**`com.siemens.mp.io.comm`**

`PrivateInputStream`, `Protocol`

**`com.siemens.mp.io.drmfile`**

`PrivateDrmInputStream`, `Protocol`

**`com.siemens.mp.io.file`**

`ConnectionClosedException`, `DrmException`, `DrmFileConnection`, `FileSystemListener`,
`IllegalModeException`

**`com.siemens.mp.io.https`**

`HttpsConnection`, `HttpsConnection$CertificateExceptionHandler`, `Protocol`, `WtlsConnection`

**`com.siemens.mp.io.irda`**

`IrDA_Datagram`, `Protocol`

**`com.siemens.mp.io.j2me.file`**

`Protocol`

**`com.siemens.mp.io.j2me.siemensplatform`**

`Dbg`, `PlatformBufferedOutputStream`, `PlatformDataInputStream`, `PlatformDataOutputStream`,
`Protocol`

**`com.siemens.mp.io.j2me.siemensplatform.rmi`**

`AssyncServerStub`, `AssyncServerStub$1`, `ClientStub`, `RemoteException`, `ServerStub`,
`ServerStub$1`, `Stub`

**`com.siemens.mp.io.sms`**

`BinaryMessageObject`, `Connection`, `ConnectionListener`, `Protocol`, `SMSDatagram`,
`TextMessageObject`

**`com.siemens.mp.io.ssl`**

`Protocol`

**`com.siemens.mp.io.tls`**

`SSLStreamConnection`, `UserDialog`, `X509Certificate`

**`com.siemens.mp.io.wsp`**

`WspConnection`

**`com.siemens.mp.mmui`**

`JNCConnectionAdapter`

**`com.sun.midp.io`**

`Base64`, `BufferedConnectionAdapter`, `ConnectionBaseAdapter`, `HttpUrl`,
`NetworkConnectionBase`, `Properties`

**`com.sun.midp.io.j2me.datagram`**

`DatagramObject`, `Protocol`

**`com.sun.midp.io.j2me.http`**

`HttpConnection`, `Protocol`, `StreamConnectionElement`

**`com.sun.midp.io.j2me.socket`**

`Protocol`, `ServerSocket`

**`javax.microedition.io.file`**

`EventThread`

### Siemens graphics and widgets (48)

MIDP LCDUI and a subset of Siemens controls are implemented. The separate stock widget
toolkit, tabbed panels, preview lists and native display adapters below are missing. A MIDP
class with the same simple name cannot resolve a Siemens package reference.

**`com.siemens.mp.lcdui`**

`AsyncList`, `AsyncListInterface`, `AsyncPreviewList`, `Clipboard`, `CustomItem`, `DateField`,
`Feedback`, `FocusListener`, `ImageItem`, `Item`, `ItemFocusListener`, `ListItemFeeder`,
`MenuStateListener`, `Panel`, `PreviewList`, `PreviewListConfig`, `TabFocusListener`,
`TabSheet`, `TabView`, `TextBox`, `VideoItem`

**`com.siemens.mp.ui`**

`Bitmap`, `Constraints`, `DisplayAccess`, `Font`, `Graphics`

**`com.siemens.mp.ui.widgets`**

`Canvas`, `ChoiceGroup`, `CustomItem`, `DateField`, `DialogWidget`, `Form`, `Gauge`,
`ImageItem`, `Item`, `List`, `Menu`, `PreviewList`, `Spacer`, `StringItem`, `TabSheet`,
`TabView`, `TextBox`, `TextField`, `VideoItem`, `Widget`, `WidgetManager`, `XList`

### Siemens media (21)

FW89 routes supported Java sounds through its own player and synth. The standard MMAPI
controls that exist in FW89 do not supply these Siemens class names. Stock radio, capture and
recording services have no equivalent Java integration here.

**`com.siemens.mp.media`**

`FramePositioningControl`, `InternalRadioHandlingControl`,
`InternalRadioHandlingControl$NativeRadioParams`, `MetaDataControl`, `MmapiEventAccessor`,
`MyManager`, `OnHookListener`, `PlaybackPlayer`, `RadioPlayer`, `RadioPlayerListener`,
`RateControl`, `RecordControl`, `RecordingPlayer`, `RecordingPlayer$VideoEncodingParameters`,
`StopTimeControl`, `ToneControl`, `TonePlayer`, `Tracer`, `TunerControl`, `VideoControl`,
`VolumeControl`

### Runtime, launch and diagnostics (36)

FW89 launches suites through javad and phoneME. It does not recreate the EL71 application
manager, isolate helpers, launcher arguments, logging framework or internal test and
statistics services. The two named character readers are also absent from this CLDC build.

**`com.siemens.mp.ams.midmgr`**

`DialogMidlet`, `IsolateMain`, `MidletManager`, `StaticsPool`

**`com.siemens.mp.couiosTestManager`**

`TestHandler`

**`com.siemens.mp.impl.event`**

`Event`, `Queue`

**`com.siemens.mp.java.lang`**

`Math`, `PsyncObject`

**`com.siemens.mp.log`**

`Appender`, `Level`, `LogConfiguration`, `LogManager`, `Logger`, `PropertyConfigurator`

**`com.siemens.mp.log.appenders`**

`ConsoleAppender`, `FileAppender`, `SerialAppender`, `SocketAppender`

**`com.siemens.mp.log.event`**

`LoggingEvent`

**`com.siemens.mp.log.helpers`**

`ISO8601DateFormat`

**`com.siemens.mp.menu`**

`ArgumentListener`, `Arguments`

**`com.siemens.mp.midlet`**

`ArgumentListener`, `Arguments`, `MIDlet`

**`com.siemens.mp.mmistatistics`**

`MmiStatistics`

**`com.sun.cldc.i18n.j2me`**

`Big5_Reader`, `GB2312_Reader`

**`com.sun.cldc.io.j2me.resource`**

`Protocol`

**`com.sun.cldc.isolate`**

`AppImageWriter`, `Isolate`, `IsolateResourceError`, `IsolateStartupException`, `Util`,
`Verifier`

### Siemens application services (33)

These interfaces and beans connect stock Java applications to the Siemens service registry.
FW89 has its own native applications and service interfaces. There is no Jamos registry
binding them to these names.

**`com.siemens.mp.jamos`**

`Jamos`, `JamosBeanFactory`, `JamosBeanLifecycle`, `JamosBeanRegistry`, `JamosException`,
`JamosInterface`, `JamosMIDlet`, `LifecycleJamosBean`

**`com.siemens.mp.jamos.bean.service.camera`**

`CameraUIBean`, `CameraUIBeanFactory`

**`com.siemens.mp.jamos.bean.service.mediafolder`**

`MediaFolderUIBean`, `MediaFolderUIBeanFactory`

**`com.siemens.mp.jamos.bean.service.mediaplayer`**

`MediaPlayerUIBean`, `MediaPlayerUIBeanFactory`

**`com.siemens.mp.jamos.bean.service.memoryassistant`**

`MemoryAssistantBean`, `MemoryAssistantFactory`

**`com.siemens.mp.jamos.bean.service.menu`**

`JamosMenuBean`, `JamosMenuFactory`

**`com.siemens.mp.jamos.bean.service.personalization`**

`PersonalizationUIBean`, `PersonalizationUIBeanFactory`

**`com.siemens.mp.jamos.bean.service.registrationwizard`**

`RegistrationWizardBean`, `RegistrationWizardFactory`

**`com.siemens.mp.jamos.bean.service.worldclock`**

`WorldClockBean`, `WorldClockFactory`

**`com.siemens.mp.jamos.ifx.service.camera`**

`CameraUI`

**`com.siemens.mp.jamos.ifx.service.mediafolder`**

`MediaFolderUI`

**`com.siemens.mp.jamos.ifx.service.mediaplayer`**

`MediaPlayerUI`

**`com.siemens.mp.jamos.ifx.service.memoryassistant`**

`MemoryAssistantEntry`

**`com.siemens.mp.jamos.ifx.service.menu`**

`JamosMenu`, `JamosMenuEventListener`

**`com.siemens.mp.jamos.ifx.service.personalization`**

`PersonalizationUI`

**`com.siemens.mp.jamos.ifx.service.registrationwizard`**

`RegistrationWizard`

**`com.siemens.mp.jamos.ifx.service.worldclock`**

`WorldClockEntry`

### Built-in Siemens applications (261)

This group includes the stock calculator, clocks, setup tools, menu, messaging screens and
their shared helpers. They belong to the original application suite. FW89 does not bundle that
suite. If a third-party MIDlet needs a specific helper, check whether it already supplies the
class before adding a compatible implementation.

**`com.siemens.mp.app`**

`Application`, `BufferedInputStream`, `Comparable`, `Feature`, `GlobalManager`,
`InsufficientMemoryException`, `JavaAppsRegistry`, `ListData`, `ListManager`, `MessageBox`,
`OptionsMenuChange`, `PersistableObject`, `PersistenceManager`, `Registry`, `Sorter`,
`TickOptionsMenu`, `Time`, `TimeItem`, `TimeItem$1`, `UIException`, `Utils`

**`com.siemens.mp.app.alarmclock`**

`AlarmClock`, `AlarmClockTime`, `AlarmDayList`, `AlarmDays`, `AlarmMainScreen`, `AlarmRegistry`

**`com.siemens.mp.app.calculatorconverter`**

`AddOrEditCurrency`, `CalcConvApp`, `Calculator`, `CalculatorCore`, `CalculatorData`,
`CalculatorUI`, `Category`, `EnterNewBaseCurrency`, `InputLine`, `NameList`, `SharedData`,
`Unit`, `UnitConverter`, `UnitConverterCore`, `UnitConverterData`, `UnitConverterUI`,
`UnitConverterUI$UnitConverterUIDummy`

**`com.siemens.mp.app.countdown`**

`ChangeScreen`, `Countdown`, `CountdownCanvas`, `CountdownTime`, `SetupCountdownScreen`

**`com.siemens.mp.app.datecalc`**

`DateCalculator`, `DateCalculatorScreen`, `ResultScreen`, `UnitName`

**`com.siemens.mp.app.demomode`**

`DemoAppMIDlet`, `FileSystemResource`, `ViewerAdapter`, `ViewerAdapter$1`, `ViewerAdapter$2`,
`XmlParser`

**`com.siemens.mp.app.demomode.helper`**

`CameraSlide`, `ImageSlide`, `Slide`, `SlideShow`, `Sound`, `VideoSlide`

**`com.siemens.mp.app.demomode.parser`**

`BufferedInputStream`, `FilterInputStream`, `KXmlReader`, `ParserHandler`, `XmlReaderEngine`

**`com.siemens.mp.app.demomode.view`**

`CameraViewer`, `ImageViewer`, `ImageViewer$1`, `ImageViewer$SlideCanvas`, `VideoViewer`,
`VideoViewer$1`, `VideoViewer$VideoCanvas`, `Viewer`

**`com.siemens.mp.app.flexmenu`**

`AnimateIcon`, `BackCommandNativeMacro`, `BufferedInputStream`, `CanvasMenuViewer`, `HelpForm`,
`Icon`, `Icon$1`, `Icon$2`, `MenuAlert`, `MenuCommand`, `MenuContainer`, `MenuContainer$1`,
`MenuContainerInterface`, `MenuController`, `MenuController$ActionEvent`, `MenuData`,
`MenuData$IconReader`, `MenuItem`, `MenuLoader`, `MenuLoader$1`, `MenuText`, `MenuViewer`,
`NativeMenuData`, `NativeMenuDataListener`, `NativeMenuDataManager`, `NewArgumentTimer`,
`Properties`, `RefreshItem`, `StartParseThread`, `StateInformation`, `StateStack`, `UIRegistry`

**`com.siemens.mp.app.flexmenu.action`**

`Action`, `BrowserAction`, `CallAction`, `EmbeddedAction`, `HelpDialogAction`, `JavaAction`,
`MenuOptionsAction`, `SMSAction`, `SubmenuAction`

**`com.siemens.mp.app.flexmenu.i18n`**

`ResourceCache`, `ResourceInternalMsg`

**`com.siemens.mp.app.flexmenu.ui`**

`AbstractPanel`, `CarrouselIcon`, `CarrouselMenuViewer`, `CarrouselPanel`, `CarrouselScrollBar`,
`CubeMenuViewer`, `CubeModel`, `CubeScrollBar`, `GridMenuViewer`, `GridPanel`, `ListContent`,
`ListHelper`, `ListMenuViewer`, `ListPanel`, `MenuOptionsPopup`, `PreviewListMenuViewer`,
`ScrollBar`, `SimpleListMenuViewer`, `SimpleMenuViewer`, `SnapshotIcon`, `SnapshotMenuViewer`,
`SnapshotPanel`, `SnapshotPanel$1`, `SnapshotScrollBar`, `ViewerHelper`

**`com.siemens.mp.app.imps.imui`**

`ChatScreen`, `Commands`, `Contact`, `ContactDetailScreenListener`, `ContactManager`,
`ContactsCommandListener`, `Conversation`, `ConversationElement`, `Customization`, `EmotIcon`,
`EmotIcon$ImageGrid`, `Group`, `GroupManager`, `GroupMember`, `GroupsCommandListener`,
`IMCommandListener`, `IMInfoMessage`, `IMInfoMessageManager`, `IMList`, `IMMenus`, `IMUI`,
`IMUserInterface`, `IMUserInterface$InfoMessagesCommandListener`,
`IMUserInterface$OfflineMenuListener`, `IMUserInterface$SavedConversationsCommandListener`,
`ListManager`, `Message`, `MessageData`, `MiniCanvas`, `Options`, `ParsingItem`,
`ParsingItem$HLObj`, `ParsingItemText`, `SavedConversation`

**`com.siemens.mp.app.imps.jamos`**

`JamosCallbackInterface`, `JamosCallbackServerStub`, `JamosConstants`, `JamosInterface`,
`JamosWrapper`, `JamosWrapper$1`, `JamosWrapper$SyncObject`

**`com.siemens.mp.app.imps.pmui`**

`BaseCommandListener`, `Commands`, `IMBlockListListener`, `IMPendingRequestListListener`,
`IMPrivateListListener`, `IMWatcherListListener`, `InfoMessage`, `MyPresence`, `MyPresence$1`,
`MyPresence$SyncObject`, `MyPresenceCommandListener`, `MyPresenceUI`, `MyText`, `OtherPresence`,
`PMList`, `PMList$1`, `PMList$SyncObject`, `PMMenus`, `PMUserInterface`,
`PMUserInterface$InfoMessageCommandListener`, `PoCPendingRequestListListener`,
`ProviderSettings`, `ProviderSettings$1`, `ProviderSettings$SyncObject`

**`com.siemens.mp.app.imps.util`**

`BaseUserInterface`, `BaseUserInterface$ApplicationTimeout`, `Constants`, `ConvertUTF`,
`OwnAlert`, `ProviderResourceManager`, `ScreenManager`, `Settings`, `SpinButton`, `Tokens`,
`Trace`, `XListContactSelection`, `XListContactSelection$SelectableContact`

**`com.siemens.mp.app.memoryassistant`**

`BufferedInputStream`, `DriveEntry`, `FileBrowser`, `FileEntry`, `FileSystemEntry`,
`FolderEntry`, `GifDecoder`, `GifDecoder$GifFrame`, `ImageCanvas`, `ImageCanvas$1`,
`MemoryAssistant`, `MemoryAssistantCore`, `MemoryAssistantScreen`, `MemoryAssistantScreen$1`

**`com.siemens.mp.app.registrationwizard`**

`Message`, `RegWizController`, `RegWizMIDlet`, `ScreenBuilder`, `Sender`

**`com.siemens.mp.app.startupassistant`**

`DateTimeForm`, `DateTimePanel`, `StartupAssistant`

**`com.siemens.mp.app.stopwatch`**

`RenameScreen`, `Stopwatch`, `StopwatchCanvas`, `TimeList`

**`com.siemens.mp.app.worldclock`**

`City`, `SearchCityList`, `WorldClock`, `WorldClockCore`, `WorldClockInit`, `WorldClockNITZ`,
`WorldMap`, `Zone`

**`com.siemens.mp.app.xml`**

`XMLAttributes`, `XMLElements`, `XMLParser`
