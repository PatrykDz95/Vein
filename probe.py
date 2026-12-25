import socket, ssl, struct, time
def connect(cid): 
    b=b"\x00\x04MQTT\x04\x02\x00\x3c"+struct.pack(">H",len(cid))+cid
    return bytes([0x10,len(b)])+b
def talk(host, port, cid, tls=False, wait=0):
    try:
        s=socket.create_connection((host,port),10); 
        if tls:
            c=ssl.create_default_context(); c.maximum_version=ssl.TLSVersion.TLSv1_2; s=c.wrap_socket(s,server_hostname=host)
        time.sleep(wait); t=time.time(); s.settimeout(20); s.sendall(connect(cid)); r=s.recv(100); print(host,port,cid,tls,wait,"->",r,"%.2f s"%(time.time()-t))
    except Exception as e: print(host,port,cid,tls,wait,"->",repr(e))
for cid in (b"vein-12345678901", b"vein-20385000123", b"abc", b"mosq-xyz"):
    for h in ("test.mosquitto.org","broker.hivemq.com"): talk(h,1883,cid)
talk("test.mosquitto.org",8886,b"vein-12345678902",True); talk("test.mosquitto.org",8886,b"vein-12345678903",True,3)
def https(host, wait):
    try:
        c=ssl.create_default_context(); c.maximum_version=ssl.TLSVersion.TLSv1_2
        s=socket.create_connection((host,443),10); time.sleep(wait); s=c.wrap_socket(s,server_hostname=host); s.settimeout(20)
        s.sendall(b"GET / HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n"%host.encode()); r=s.recv(3000); print(host,"wait",wait,r[:200])
    except Exception as e: print(host,"wait",wait,repr(e))
for w in (0,2,4,6,11): https("valid.x1.test-certs.letsencrypt.org",w)
https("letsencrypt.org",0)
