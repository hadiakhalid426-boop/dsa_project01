dsa mini project 01

# Understanding of Project and How It Should Be Started

I started with implementing the stack class that has nodes in each index, that wasnt difficult, but the last function of snapshot into needed understanding.

Ive written my understanding from line 116 to 122 in comments.

To understand snapshot I first read through what frame means and what a timeline is.

Then I implemented the timeline class, was technically a doubly linked list but data as snapshot.

There were no such difficulties in implementing it, bas record wala func mey aik masla aya tha wo sahi kerlia.

# understanding every struct

variable: isme bas name or uski vale store kerni

frame: hamey aik function call ki state pata chalti hai

jiske andar funcation name ayega, argc tells us ke func me kitne parameters aye hain,

or in argv ki array we have function ke parameters values

locals are the variables jo fucntion ke andar baney and so we have locals ka count. 

returnLine tells ke jab fucntion execute hogya pur to kaha ja ker continue hona in main?

like this hamare pas frame stack hai jisme har fucntion ki call state store hoti hai.

snapshot: live state of pura stack, copy kerke rakh leta, and stack depth is us time per us copy huye huye ki depth

TTDBHeader: it is for .tdbg file , binary debigger file?

we will see the rest when we call them and see kaha use hore hain



# iam now on 0x0 (is the function valid)
why inside loop we use size_t instead of int kyuki we are comparing sizes like container lengths .size() etc to size_t is an unsigned integer type guaranteed to be large enough to represent the size of any possible object.

also like we have 32 bit and 64 bit, to i can adapt itself unke liye

# ON 0x1
why we need source.bin and resolve.bin: to jump over cause we have calls etc yk

resolve.bin has offset is of 8 bytes, string size is of 4 bytes, string is of that many bytes jitna string ka size ho

we have next offset ka formula = offset+8+ 4+ string size

we can later on say is offset per ye record rakha hai

achah iam writing my understanding and explainations comments me bhe sath sath, baki necessary cheeze idher add ker ri

write resolve record me size nai given to wo ham khud calculate ker lete hain

firsrt i simply wrote it like: int32_t size = text.size(), lekin phir because binary file format ke liye size filed int 32 hai, or text.size size t return kerta, so intentionally convert kerne ke liye

Pichli baar write kerte huye hum file format ke liye cast kar rahe thay int 32 mein. Ab hum function return type ke saath comparison ke liye cast kar rahe hain size t me

fread() returns size_t, while size is int32_t.
Convert size to size_t for a type-consistent comparison.


acha so last resolve program wale func mein, jab hamare pas func ho to hamne fun array me stor ekerni uski position and name, or jab call to positon and name in patches

in resolver wb+ means:

w = create/truncate the file

b = binary mode.

+ = allow both reading and writing

Because resolver pehle records write karega, phir wapas seek karke CALL offsets overwrite karega.

writeResolveRecord() humein record ki starting position return karta hai, Hum isi position ko FuncEntry aur PendingPatch mein use karenge.

JAB FUNC ENCOUTNER KEREYIN TO YAD RAKHNA HAI KE : starting byte position of its FUNC record

JAB CALL ENCOUNTE RKERYEIN TO PHIR YAD RAKHNA HAI: IS CALL record ke offset field mein baad mein FUNC ka address likhna hai


# checking resolver chal ra hai ya nai

<img width="1268" height="402" alt="image" src="https://github.com/user-attachments/assets/e1578106-71c5-4f42-ae6f-700349309862" />

<img width="1164" height="250" alt="image" src="https://github.com/user-attachments/assets/af434e98-fac4-48c6-8a94-33773c121238" />

prove cal patched at 63 and func foo starts at 63 aswell

# ON 0x2 (execution)

ab 0x2 mein resolve.bin ki instructions execute kerni hain. 0x1 mein sirf function addresses resolve huye thay, ab variables update honge, function calls hongi and har instruction ke baad snapshot save hoga.



# tokenizeLine()
line ko words mein break kerene ke liye,
MAX_TOKENS also checked 

# buildSnapshot()

isme new Snapshot banate hain and snapshot_into() current callStack ke frames copy ker deta hai.

stackDepth batata hai kitne frames copy huye matlab har instruction ke baad us moment ki state save hojati hai. live stack baad mein change ho bhi jaye to old snapshot same rahega.

# findVariable()

variables do jagah ho sakte hain, argv mein parameters ya locals mein local variables, so findVariable dono arrays mein search karta hai.

agar variable mil jaye to pointer otherwise nullptr return, pointer isliye because original variable ki value update kerni hai yk

# getValue()

operand hamesha number nahi hota like add x y mein y variable ho sakta hai.

so findVariable se  pehle variable dhoondta hai, warna stol() se number invalid ya  out of range error check too


## executeProgram loop

pc is program counter its resolve.bin ka byte number jahan agli instruction rakhi hai.


whats each iteration doin:

1. fseek(pc): file ka pointer us instruction par le jao.
2. readResolveRecord: wo ek record (offset + size + line) parh lo.
3. ftell: ab file ka pointer agle record par hai, ye nextPc hai.
4. tokenizeLine: line ko words mein todo (keyword, naam, params).
5. Keyword ke hisab se kaam karo, phir snapshot record karo.

why we compute next pc call branch se pehle:
call kerke to pointer called func me chala jayega to it should knwo na ke usne wapis kaha ana hai so pehel se compute kerna hota


pc ki next movement in diff cases:

- Normal instruction: pc = nextPc (record ke baad wala).
- call: pc = foo ki position (jump).
- func_end: pc = returnLine (wapas caller mein, call ke baad wali instruction par).

each instruction:


func ke liye our frame is already made isliye yahan naya frame nahi banta. Sirf check hota hai ke header ka naam current frame ke naam se
match karta hai. Match na ho to "Unexpected function header" error


set (e.g  set k 10)  par pehle getValue se value 10 milti hai. Phir findVariable k dekhta hai ke k pehle se hai ya nahi, agar ho to value update hojati verna locals mein naya k banjata.


add/ sub/ mul/ div:  (e.g add b 5) par b ko dhoond kar uski value se result nikale ga


call: call par us record ke offset me call hone wala pc hota he hai jp target pc hai


func_end: current frame pop hota hai and stack khali ho gaya to main khatam verna parameters ki final values asli variables ki values ban jati hain ( jese foo mein b=15, main mein k=15 ki value hoti hai) or pc = returnLine.


## Changes after review:

Change 1: Extra stacks (sync aur limit issues wale) hatakar ab boundNames array aur frame.argc use kia hai.

Change 2: Literal arguments (jaise 5) par return hone wala "missing variable" error fix kar diya hai, ab variable na milne par copy back skip ho jata hai.

Change 3: Debugging behtar karne ke liye temporary printTimeline() function lagaya hai jo har snapshot par exact variable aur argument values print karta hai.
a dikhta. printTimeline
mein step 5 par foo{b=15} aur main{k=10} saaf dikhta hai, aur galat value foran pakri
jati.


# testing 0x2

<img width="940" height="818" alt="image" src="https://github.com/user-attachments/assets/fb73fdfb-38f4-4f9c-b9c9-b7c3eeb30c0c" />


# on 0x3

ab 0x3 mein timeline ke snapshots ko session.tdbg binary file mein save kerna hai.

0x2 mein snapshots memory mein store horahay thay, ab unko file mein write karenge taake baad mein access kar saken.

# writeInt32(), writeInt64(), writeString()

binary file mein integers write kerne ke liye hain orr strings ko directly write nahi ker sakte because string ke andar pointer waghera hota hai, so pehle length write ki then actual characters.

# writeVariable()

variable mein name and value hai, so writeString se name aur writeInt32 se value save ki.

# writeFrame()

frame mein function name, arguments, returnLine and local variables hotay hain.

so inko one by one write kiya. argv mein sirf argc jitne arguments and locals mein sirf localCount jitne variables not compelte array.

# writeSnapshot()

snapshot mein callStack hota hai, so pehle stackDepth write ki and phir jitne frames hain unko writeFrame se save kiya.

# writeHeader()

header mein TTDB magic, version, stepCount and indexOffset store hota hai.

indexOffset batata hai ke file mein index array kahan start hoti hai.

# writeTdbg()

pehle file open ki and placeholder header write kiya because indexOffset abhi pata nahi tha.

phir timeline ke nodes traverse kiye and har snapshot write karne se pehle ftell() se uski starting position index array mein store ki.

snapshots ke baad index array file mein write ki and actual indexOffset mil gaya.

last mein fseek se file ke start par wapas gaye and header update ker diya.

index ka purpose ye hai ke kisi bhi snapshot par directly jump kar saken without reading all previous snapshots.

# testing 0x3

pehle compilation error aya because writeInt32 and writeInt64 ki declarations writeHeader se pehle nahi thi, so function prototypes add kiye.

phir program successfully run hua and session.tdbg generate hogayi.

6 snapshots record huye and file size 276 bytes thi.

hexdump mein TTDB magic, version 1, stepCount 6 and indexOffset 228 mila.

6 index entries hain, each 8 bytes, so 228 + 48 = 276 which matches file size.

index offsets bhi check kiye, last snapshot 224 par start hota hai and index 228 par.

<img width="1288" height="886" alt="image" src="https://github.com/user-attachments/assets/135c89ab-d748-4549-a460-52ad6c083941" />

<img width="1986" height="300" alt="image" src="https://github.com/user-attachments/assets/0fb71bae-1587-4edc-9820-ec263758f12b" />




# PHASE 2
implemented queue, acceptor thread inserts clients into the queue or dispatcher thread removes clients from the queue.Because these two threads can access the queue at the same time, we need a mutex to protect it. mutex is not held while the dispatcher talks to the server verna  acceptor wouldn't be able to add new clients while the server is busy ryt.

what socket is my understanding: endpoint of communication lik we need two different sockets because it communicates with two different programs

sendAll func: send wala problem ke aik time per sare bytes nai bheje jate chunks me jate wo, so we have to endure ke sare bytes chale gaye hain in our implementation, ssize_t signed type to represent negative values for errors

senError: agar server busy hai or already client wait ker re hain or queue me add nai hota client to client ko pata hona chaiye ke response me tdbg file hai ya  error message.


A checksum is a small value calculated from data, used to check whether that data has changed or become corrupted.The receiver recalculates and compares it.

CRC-32: A checksum algorithm that produces a 32-bit (4-byte) result.

Status: One byte, 0 for success and 1 for error.
Payload: The actual message or .tdbg file bytes.
Response format: status,payload, crc CRC is calculated over status + payload.
createListenSocket(): Creates a TCP socket, sets options, binds it to a local port, and starts listening for clients, listen() makes it ready to receive connections. main kam iska: it is used by the load balancer to wait for clients.

connectToServer will be used by the load balancer to connect to the backend server

connectToServer() creates a TCP socket and tries to connect it to the backend server's IP address and port. Unlike createListenSocket(), which waits for incoming connections, this function initiates a connection. We use inet_pton() to convert the server IP into binary format and connect() to establish the TCP connection. If anything fails, we close the socket and return -1. Otherwise, we return the connected socket.

The & tells the shell to start the program in the background, system() executes the shell command, 0 means successful command

startServer creates a command like ./server 5001 & and executes it using system(). The & starts the server in the background so the load balancer can continue running. 

connectToServerWithWakeup first tries connecting to the existing server. If the connection fails, it calls startServer and retries connecting up to 50 times, waiting 100 ms between attempts. If the server becomes available, it returns the connected socket. Otherwise, it returns -1.


relayOneClient: connects to the backend server using connectToServerWithWakeup, forwards the client's source code to the server and the servers response back to the client, then closes both sockets.

recv: receives bytes from a socket. Positive means bytes received, 0 means sender finished sending, -1 means error.

relayStream: reusable function for forwarding bytes in either direction. Keeps the last 4 bytes because they contain the checksum. Calculates CRC while forwarding and only sends the checksum if it matches.

memmove(): moves the remaining 4 bytes to the beginning of the buffer so they are preserved for the next recv.

shutdown(SHUT_WR): tells the server that we have finished sending data but keeps the receiving side open so we can receive its response.

acceptLoop: aontinuously accepts incoming client connections and adds them to the pending clients queue.

accept: accepts an incoming connection and returns a new socket for communicating with that client.


clientInfo: stores the client's socket, IP address, port and arrival time.

mutex: prevents multiple threads from accessing and modifying the queue simultaneously.

lock_guard: automatically locks and unlocks the mutex within its scope.

Queue limit: maximum eight pending clients. If the queue is full, send an error and close the new client's socket.

Acceptor thread: only accepts and queues clients. It does not communicate with the backend server.

dispatcherLoop(): Continuously removes clients from the pending queue and processes them in FIFO order.


found: Boolean variable that tells us whether a client was successfully dequeued.

usleep(10000): Pauses the thread for 10 milliseconds when the queue is empty to avoid unnecessary CPU usage.

difftime: Calculates the client's waiting time in seconds.

waiting limit: if a client has waited for more than 30 seconds, close its socket without processing it.

mutex only locked while accessing the queue, not while processing clients.

relayOneClient: handles one client's complete communication with the backend server.

signal handler: Handles Ctrl + C by setting flag = 0.

thread: Starts a function in a separate thread.

join: Waits for a thread to finish execution.

Cleanup: Closes the listening socket and all remaining pending client sockets before exiting.




PHASE 2 - SERVER NETWORKING

Added a destructor to Timeline because now the server will process multiple requests instead of exiting after one program.

created a listening socket so the server can accept connections from the load balancer.

implemented sendAll to make sure all bytes are sent.

Made sendChecksum a separate function because both error messages and debug files need a checksum. sendError sends status 1, the error message and CRC32. receiveSource receives the source file in chunks instead of loading the whole file into memory.

Kept the last 4 bytes separately for checksum verification, similar to the load balancer. The first byte is the status, so it is included in CRC calculation but not written into source.bin. if the received file is corrupted or incomplete, it is deleted.


sendDebugFile sends status 0, the generated tdbg file in chunks and the final checksum. used the same CRC32 algorithm and byte order in both the load balancer and server.



SERVER COMPLETION
Fixed file cleanup in executeProgram so that the file is closed even if execution throws an error.

Added a signal handler to stop the server using Ctrl+C.

Added send and receive timeouts so an inactive connection does not block the server forever.

Implemented handleClient to combine Phase 1 processing with Phase 2 networking.

If any pass fails, the server sends an error response instead of a tdbg file.

If all passes succeed, session.tdbg is sent back to the load balancer with its checksum.

Replaced the old main function with a continuous listening loop.

The server processes one request at a time and closes the connection after sending its response.

The Timeline destructor releases snapshots after every request so memory does not keep accumulating.

Used a non-blocking listening socket so the server can check the shutdown flag regularly.

helper.h (cleaning)

server and client dono ko same structs chahiye (Variable, Frame, Snapshot, TTDBHeader), so ye helper.h mein move ker diye. constants, crc32Update, sendAll and setSocketTimeout bhi yahin hain, taake same code 3 files mein repeat na ho.

inline: helper.h kafi .cpp files mein include hota hai, inline se same function baar baar define hone ka masla nahi hota


Load balancer changes after review:

Threads: dispatcherLoop ab main thread mein chalta hai, sirf acceptLoop ka alag thread hai (2 threads instead of 3).

Socket mode (Mac): Accepted socket ko wapas blocking banaya kyunki Mac per listening socket ka non-blocking mode copy ho kar recv foran fail kar sakta tha.

Timeout: Timeout lagaya taake quiet/idle client se baqi clients block na hon.

Safe error close (closeAfterError): Close karne se pehle upload ke baqi bytes read karte hain taa-ke connection reset na ho aur error message gum na ho.

Signal safety: Flag ko volatile kiya kyunki signal handler usko change karta hai.

Server save path: Received code ab received.bin mein save hota hai, source.bin mein nahi, taa-ke same folder se client chalne per user ki source.bin overwrite na ho.


PHASE 2 CLIENT.cpp


client sirf load balancer se baat kerta hai, wo bhe sirf start command per. uske baad next, prv, jmp sab local .tdbg file se chalte hain.

Part A: network

TrailerChecker: hamesha last 4 bytes rok ke rakhta hai, kyuki jab tak stream khatam na ho pata nahi chalta ke checksum kaunse bytes hain. end per verify() unko hamare calculated CRC se compare kerta hai.

uploadSource: status 0 + source code + CRC bhejta hai chunks mein, phir shutdown(SHUT_WR) matlab upload finished.

receiveResponse: pehla byte status hai. 0 ho to payload file mein save, 1 ho to payload error message hai. checksum match na ho to file delete.

requestDebugFile: file check, connect, upload, download. upload fail ho phir bhi reply read kerte hain kyuki LB ne "server busy" bheja ho sakta hai.

Part B: .tdbg read kerna

read functions server ke write functions ka ulta hain, same order mein.

header ko field by field read kia, kyuki struct mein padding hoti hai (24 bytes) but file mein header 20 bytes ka hai.

readSnapshotAt: index[step] se position milti hai, fseek se seedha wahan jump. pehle wale snapshots read nahi kerne parte.

damaged file check: magic, version, index ka size, and har count array ki limit ke andar hai ya nahi.

Part C and D: session and commands

DebugSession yaad rakhta hai ke file open hai ya nahi and hum kis step per hain.

next, prv, jmp sab moveBy(delta) use kerte hain: next = +1, prv = -1, jmp = +n ya -n. range se bahar ho to wahin rehte hain and message print hota hai.

cmdStart: pehle temp file mein download, phir open kerke check, phir purani session replace. is tarha download fail ho to old session safe rehta hai.



Part E and F: printing and loop

callStack[0] top frame hai yani jo function abhi chal raha hai (-> se dikhaya). last step per stack khali hota hai kyuki main khatam ho gaya.

runCommand line ko words mein torta hai and command match kerta hai. error se loop khatam nahi hota, sirf quit/exit ya input end se.

Error cases
Case	Kya hota hai
Queue full:	"server busy, try again later"
Server start na ho:	"backend server failed to start"
Client 30 sec se zyada queue mein:	socket close, no reply
Upload checksum mismatch:	error client ko jata hai
Reply checksum mismatch:	client file delete kerta hai, "checksum mismatch, response corrupted"
Bad .tdbg file:	"server sent a damaged .tdbg file", old session rehta hai
How to run

g++ -std=c++17 server.cpp -o server

g++ -std=c++17 -pthread load_balancer.cpp -o load_balancer

g++ -std=c++17 client.cpp -o client

terminal 1: ./load_balancer 127.0.0.1 5001 (server khud start hojata hai)

terminal 2: ./client 127.0.0.1 5000 and phir start source.bin



# testing

<img width="1302" height="1318" alt="image" src="https://github.com/user-attachments/assets/917b3e77-a306-4295-b707-12bf72b4edb9" />

<img width="756" height="478" alt="image" src="https://github.com/user-attachments/assets/26256286-92ae-496c-b0f0-739fed54f6fc" />





