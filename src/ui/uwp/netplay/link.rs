// UWP-PORT: how players in a room exchange messages before they are connected to each other.
//
// Every message is encrypted with a key derived from the room code. The host runs a small WebSocket
// server for its own network and, when the router allows it, for the internet. It can also use public
// Nostr relays, which only pass the encrypted messages on. The host forwards between them. (D-46)

use super::lobby::Packet;
use futures::{SinkExt, StreamExt};
use ring::aead;
use sha2::Digest;
use std::collections::{HashSet, VecDeque};
use std::net::{Ipv4Addr, SocketAddrV4};
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::net::{TcpListener, UdpSocket};
use tokio::sync::broadcast;
use tokio_tungstenite::tungstenite::Message;

/// Crockford base32: no I, L, O or U, so codes can be read aloud.
const ALPHABET: &[u8; 32] = b"0123456789ABCDEFGHJKMNPQRSTVWXYZ";
const CODE_LENGTH: usize = 8;
const DIRECT_LENGTH: usize = 18;
const KEY_ROUNDS: u32 = 200_000;
const MAX_FRAME: usize = 64 * 1024;
const MAX_CONNECTIONS: usize = 8;
const NOSTR_KIND: u32 = 21064; // 20000-29999: relays pass these on and do not store them
pub const DISCOVERY_PORT: u16 = 45063;
const FIRST_PORT: u16 = 45064;

pub const RELAYS: &[&str] = &[
    "wss://relay.damus.io",
    "wss://nos.lol",
    "wss://relay.primal.net",
    "wss://nostr.mom",
    "wss://relay.nostr.net",
    "wss://offchain.pub",
];

pub fn random_bytes<const N: usize>() -> [u8; N] {
    use ring::rand::SecureRandom;
    let mut bytes = [0; N];
    ring::rand::SystemRandom::new()
        .fill(&mut bytes)
        .expect("system random numbers");
    bytes
}

fn encode_base32(mut value: u128, length: usize) -> String {
    let mut text = vec![0; length];
    for digit in text.iter_mut().rev() {
        *digit = ALPHABET[(value & 31) as usize];
        value >>= 5;
    }
    String::from_utf8(text).unwrap_or_default()
}

pub fn new_code() -> String {
    let random = u64::from_be_bytes(random_bytes::<8>());
    encode_base32(u128::from(random), CODE_LENGTH)
}

/// What the player typed: a room code, or a direct code that also holds the host's address.
#[derive(Debug, PartialEq, Clone)]
pub enum Invite {
    Room(String),
    Direct(String, SocketAddrV4),
}

pub fn parse_invite(text: &str) -> Option<Invite> {
    let mut code = String::new();
    for character in text.chars() {
        let character = match character.to_ascii_uppercase() {
            '-' | ' ' => continue,
            'O' => '0',
            'I' | 'L' => '1',
            other => other,
        };
        if !character.is_ascii() || !ALPHABET.contains(&(character as u8)) {
            return None;
        }
        code.push(character);
    }
    if code.len() == CODE_LENGTH {
        return Some(Invite::Room(code));
    }
    if code.len() != DIRECT_LENGTH {
        return None;
    }
    let (room, address) = code.split_at(CODE_LENGTH);
    let value = address.bytes().fold(0u64, |value, character| {
        let digit = ALPHABET.iter().position(|c| *c == character).unwrap_or(0);
        (value << 5) | digit as u64
    }) >> 2;
    let ip = Ipv4Addr::from((value >> 16) as u32);
    Some(Invite::Direct(
        room.to_string(),
        SocketAddrV4::new(ip, value as u16),
    ))
}

pub fn direct_code(room: &str, address: SocketAddrV4) -> String {
    let value = (u128::from(u32::from(*address.ip())) << 16) | u128::from(address.port());
    format!(
        "{room}{}",
        encode_base32(value << 2, DIRECT_LENGTH - CODE_LENGTH)
    )
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

fn unhex(text: &str) -> Option<Vec<u8>> {
    if !text.len().is_multiple_of(2) || !text.is_ascii() {
        return None;
    }
    (0..text.len())
        .step_by(2)
        .map(|index| u8::from_str_radix(&text[index..index + 2], 16).ok())
        .collect()
}

type Nonce = [u8; aead::NONCE_LEN];

pub struct Link {
    key: aead::LessSafeKey,
    topic: String,
    forward: bool,
    seen: Mutex<(HashSet<Nonce>, VecDeque<Nonce>)>,
    outgoing: broadcast::Sender<(u32, Arc<Vec<u8>>)>,
    incoming: broadcast::Sender<Arc<Packet>>,
    next_origin: AtomicU32,
    /// Public relays connected right now.
    pub relays: AtomicU32,
    /// Direct WebSocket connections to or from other players.
    pub sockets: AtomicU32,
}

const SELF: u32 = 0;

impl Link {
    /// Slow on purpose: the code is short, so each guess has to be expensive.
    pub fn new(code: &str, forward: bool) -> Arc<Link> {
        let mut secret = [0u8; 64];
        ring::pbkdf2::derive(
            ring::pbkdf2::PBKDF2_HMAC_SHA256,
            std::num::NonZeroU32::new(KEY_ROUNDS).unwrap(),
            b"gopher64-uwp netplay room v1",
            code.as_bytes(),
            &mut secret,
        );
        let key = aead::UnboundKey::new(&aead::CHACHA20_POLY1305, &secret[..32]).unwrap();
        Arc::new(Link {
            key: aead::LessSafeKey::new(key),
            topic: hex(&secret[32..]),
            forward,
            seen: Default::default(),
            outgoing: broadcast::channel(256).0,
            incoming: broadcast::channel(256).0,
            next_origin: AtomicU32::new(SELF + 1),
            relays: AtomicU32::new(0),
            sockets: AtomicU32::new(0),
        })
    }

    pub fn subscribe(&self) -> broadcast::Receiver<Arc<Packet>> {
        self.incoming.subscribe()
    }

    pub fn send(&self, packet: &Packet) {
        let nonce: Nonce = random_bytes();
        let mut data = serde_json::to_vec(packet).unwrap_or_default();
        self.key
            .seal_in_place_append_tag(
                aead::Nonce::assume_unique_for_key(nonce),
                aead::Aad::empty(),
                &mut data,
            )
            .expect("sealing a short message");
        let mut frame = nonce.to_vec();
        frame.append(&mut data);
        self.first_time(nonce);
        let _ = self.outgoing.send((SELF, Arc::new(frame)));
    }

    fn first_time(&self, nonce: Nonce) -> bool {
        let mut seen = self.seen.lock().unwrap_or_else(|e| e.into_inner());
        if !seen.0.insert(nonce) {
            return false;
        }
        seen.1.push_back(nonce);
        if seen.1.len() > 4096
            && let Some(oldest) = seen.1.pop_front()
        {
            seen.0.remove(&oldest);
        }
        true
    }

    /// False when the frame was not made with this room's code.
    fn receive(&self, origin: u32, frame: &[u8]) -> bool {
        if frame.len() <= aead::NONCE_LEN || frame.len() > MAX_FRAME {
            return false;
        }
        let nonce: Nonce = frame[..aead::NONCE_LEN].try_into().unwrap();
        let mut data = frame[aead::NONCE_LEN..].to_vec();
        let Ok(plain) = self.key.open_in_place(
            aead::Nonce::assume_unique_for_key(nonce),
            aead::Aad::empty(),
            &mut data,
        ) else {
            return false;
        };
        if self.first_time(nonce) {
            if self.forward {
                let _ = self.outgoing.send((origin, Arc::new(frame.to_vec())));
            }
            if let Ok(packet) = serde_json::from_slice::<Packet>(plain) {
                let _ = self.incoming.send(Arc::new(packet));
            }
        }
        true
    }

    fn origin(&self) -> u32 {
        self.next_origin.fetch_add(1, Ordering::Relaxed)
    }

    async fn pump<S>(&self, socket: tokio_tungstenite::WebSocketStream<S>)
    where
        S: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin,
    {
        let origin = self.origin();
        let mut outgoing = self.outgoing.subscribe();
        let (mut write, mut read) = socket.split();
        let mut trusted = false;
        let mut ticks = 0;
        let mut keep_alive = tokio::time::interval(Duration::from_secs(15));
        let _count = Counted::new(&self.sockets);
        loop {
            tokio::select! {
                message = read.next() => match message {
                    Some(Ok(Message::Binary(frame))) => {
                        if !self.receive(origin, &frame) { return; }
                        trusted = true;
                    }
                    Some(Ok(Message::Close(_))) | Some(Err(_)) | None => return,
                    Some(Ok(_)) => {}
                },
                frame = outgoing.recv() => match frame {
                    Ok((from, frame)) if from != origin => {
                        if write.send(Message::Binary(frame.to_vec().into())).await.is_err() { return; }
                    }
                    Err(broadcast::error::RecvError::Closed) => return,
                    _ => {}
                },
                _ = keep_alive.tick() => {
                    // A stranger that found the port has 15 seconds to prove it knows the code.
                    ticks += 1;
                    if ticks > 1 && !trusted { return; }
                    if write.send(Message::Ping(Vec::new().into())).await.is_err() { return; }
                }
            }
        }
    }
}

struct Counted<'a>(&'a AtomicU32);
impl<'a> Counted<'a> {
    fn new(counter: &'a AtomicU32) -> Self {
        counter.fetch_add(1, Ordering::Relaxed);
        Counted(counter)
    }
}
impl Drop for Counted<'_> {
    fn drop(&mut self) {
        self.0.fetch_sub(1, Ordering::Relaxed);
    }
}

fn socket_limits() -> tokio_tungstenite::tungstenite::protocol::WebSocketConfig {
    tokio_tungstenite::tungstenite::protocol::WebSocketConfig::default()
        .max_message_size(Some(MAX_FRAME * 4))
        .max_frame_size(Some(MAX_FRAME * 4))
}

/// Xbox reserves ports from 57344 up, so this does not ask for a random one.
pub async fn listen() -> std::io::Result<(TcpListener, u16)> {
    let mut last = std::io::Error::other("no port");
    for port in FIRST_PORT..FIRST_PORT + 8 {
        match TcpListener::bind((Ipv4Addr::UNSPECIFIED, port)).await {
            Ok(listener) => return Ok((listener, port)),
            Err(error) => last = error,
        }
    }
    Err(last)
}

pub async fn serve(link: Arc<Link>, listener: TcpListener) {
    let slots = Arc::new(tokio::sync::Semaphore::new(MAX_CONNECTIONS));
    let mut connections = tokio::task::JoinSet::new();
    loop {
        while connections.try_join_next().is_some() {}
        let Ok((stream, _)) = listener.accept().await else {
            tokio::time::sleep(Duration::from_millis(200)).await;
            continue;
        };
        let Ok(slot) = slots.clone().try_acquire_owned() else {
            continue;
        };
        let link = link.clone();
        connections.spawn(async move {
            let _slot = slot;
            let handshake =
                tokio_tungstenite::accept_async_with_config(stream, Some(socket_limits()));
            if let Ok(Ok(socket)) = tokio::time::timeout(Duration::from_secs(5), handshake).await {
                link.pump(socket).await;
            }
        });
    }
}

pub async fn connect(link: Arc<Link>, address: SocketAddrV4) {
    loop {
        let url = format!("ws://{address}/");
        let attempt =
            tokio_tungstenite::connect_async_with_config(url, Some(socket_limits()), true);
        if let Ok(Ok((socket, _))) = tokio::time::timeout(Duration::from_secs(6), attempt).await {
            link.pump(socket).await;
        }
        tokio::time::sleep(Duration::from_secs(2)).await;
    }
}

fn unix_time() -> i64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |time| time.as_secs() as i64)
}

/// "Sun, 27 Dec 2026 21:03:10 GMT". Relays refuse events that are a minute old, and the clock of a
/// console or PC can be wrong by more than that, so events use the clock of the relay.
fn http_date(text: &str) -> Option<i64> {
    const MONTHS: &str = "JanFebMarAprMayJunJulAugSepOctNovDec";
    let mut parts = text.split_ascii_whitespace().skip(1);
    let day = parts.next()?.parse().ok()?;
    let month = MONTHS.find(parts.next()?)? as u8 / 3 + 1;
    let year = parts.next()?.parse().ok()?;
    let mut clock = parts.next()?.split(':').map(str::parse::<u8>);
    let mut next = || clock.next()?.ok();
    let (hour, minute, second) = (next()?, next()?, next()?);
    time::Date::from_calendar_date(year, month.try_into().ok()?, day)
        .ok()?
        .with_hms(hour, minute, second)
        .ok()
        .map(|time| time.assume_utc().unix_timestamp())
}

fn nostr_event(
    key: &k256::schnorr::SigningKey,
    topic: &str,
    frame: &[u8],
    created: i64,
) -> Option<String> {
    let public = hex(&key.verifying_key().to_bytes());
    let content = hex(frame);
    let tags = serde_json::json!([["x", topic]]);
    let unsigned = serde_json::json!([0, public, created, NOSTR_KIND, tags, content]).to_string();
    let id: [u8; 32] = sha2::Sha256::digest(unsigned.as_bytes()).into();
    let signature = key.sign_raw(&id, &random_bytes::<32>()).ok()?;
    Some(
        serde_json::json!(["EVENT", {
            "id": hex(&id), "pubkey": public, "created_at": created, "kind": NOSTR_KIND,
            "tags": tags, "content": content, "sig": hex(&signature.to_bytes()),
        }])
        .to_string(),
    )
}

/// Keeps one public relay connected. The signing key is new for every room and names nobody.
pub async fn relay(link: Arc<Link>, url: &'static str, origin: u32) {
    let key = loop {
        if let Ok(key) = k256::schnorr::SigningKey::from_bytes(&random_bytes::<32>().into()) {
            break key;
        }
    };
    let mut pause = 2;
    loop {
        let attempt =
            tokio_tungstenite::connect_async_with_config(url, Some(socket_limits()), true);
        if let Ok(Ok((socket, response))) =
            tokio::time::timeout(Duration::from_secs(10), attempt).await
        {
            let started = std::time::Instant::now();
            let clock = response
                .headers()
                .get("date")
                .and_then(|date| http_date(date.to_str().ok()?))
                .map_or(0, |theirs| theirs - unix_time());
            relay_session(&link, socket, &key, origin, clock).await;
            if started.elapsed() > Duration::from_secs(60) {
                pause = 2;
            }
        }
        tokio::time::sleep(Duration::from_secs(pause)).await;
        pause = (pause * 2).min(60);
    }
}

async fn relay_session<S>(
    link: &Link,
    socket: tokio_tungstenite::WebSocketStream<S>,
    key: &k256::schnorr::SigningKey,
    origin: u32,
    clock: i64,
) where
    S: tokio::io::AsyncRead + tokio::io::AsyncWrite + Unpin,
{
    let mut outgoing = link.outgoing.subscribe();
    let (mut write, mut read) = socket.split();
    let request =
        serde_json::json!(["REQ", "room", {"kinds": [NOSTR_KIND], "#x": [link.topic]}]).to_string();
    if write.send(Message::Text(request.into())).await.is_err() {
        return;
    }
    let _count = Counted::new(&link.relays);
    let mut keep_alive = tokio::time::interval(Duration::from_secs(30));
    loop {
        tokio::select! {
            message = read.next() => match message {
                Some(Ok(Message::Text(text))) => {
                    let Ok(value) = serde_json::from_str::<serde_json::Value>(&text) else { continue };
                    match value[0].as_str() {
                        Some("EVENT") => {
                            if let Some(frame) = value[2]["content"].as_str().and_then(unhex) {
                                link.receive(origin, &frame);
                            }
                        }
                        Some("CLOSED") => return, // the relay refused the subscription
                        _ => {}
                    }
                }
                Some(Ok(Message::Close(_))) | Some(Err(_)) | None => return,
                Some(Ok(_)) => {}
            },
            frame = outgoing.recv() => match frame {
                Ok((from, frame)) if from != origin => {
                    let Some(event) = nostr_event(key, &link.topic, &frame, unix_time() + clock) else { continue };
                    if write.send(Message::Text(event.into())).await.is_err() { return; }
                }
                Err(broadcast::error::RecvError::Closed) => return,
                _ => {}
            },
            _ = keep_alive.tick() => {
                if write.send(Message::Ping(Vec::new().into())).await.is_err() { return; }
            }
        }
    }
}

pub fn relay_tasks(link: &Arc<Link>, tasks: &mut tokio::task::JoinSet<()>) {
    let origin = link.origin(); // one for all relays, so nothing is echoed between them
    for url in RELAYS {
        tasks.spawn(relay(link.clone(), url, origin));
    }
}

/// A room found on the local network.
#[derive(Clone, Debug, PartialEq, serde::Serialize, serde::Deserialize)]
pub struct Announcement {
    pub app: String,
    pub version: String,
    pub code: String,
    pub host: String,
    pub game: String,
    pub players: usize,
    pub max: usize,
    pub port: u16,
}
pub const APP: &str = "gopher64-uwp-1";

pub async fn announce(current: tokio::sync::watch::Receiver<Option<Announcement>>) {
    let Ok(socket) = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).await else {
        return;
    };
    let _ = socket.set_broadcast(true);
    loop {
        let data = current
            .borrow()
            .as_ref()
            .and_then(|announcement| serde_json::to_vec(announcement).ok());
        if let Some(data) = data {
            let _ = socket
                .send_to(&data, (Ipv4Addr::BROADCAST, DISCOVERY_PORT))
                .await;
        }
        tokio::time::sleep(Duration::from_secs(1)).await;
    }
}

pub type Found = Arc<Mutex<Vec<(Announcement, Ipv4Addr, std::time::Instant)>>>;

pub async fn discover(found: Found) {
    let socket = loop {
        match UdpSocket::bind((Ipv4Addr::UNSPECIFIED, DISCOVERY_PORT)).await {
            Ok(socket) => break socket,
            Err(_) => tokio::time::sleep(Duration::from_secs(2)).await,
        }
    };
    let mut buffer = [0; 2048];
    loop {
        let received =
            tokio::time::timeout(Duration::from_secs(1), socket.recv_from(&mut buffer)).await;
        let mut rooms = found.lock().unwrap_or_else(|e| e.into_inner());
        rooms.retain(|(_, _, seen)| seen.elapsed() < Duration::from_secs(5));
        let Ok(Ok((length, std::net::SocketAddr::V4(from)))) = received else {
            continue;
        };
        let Ok(room) = serde_json::from_slice::<Announcement>(&buffer[..length]) else {
            continue;
        };
        if room.app != APP || !matches!(parse_invite(&room.code), Some(Invite::Room(_))) {
            continue;
        }
        let entry = (room, *from.ip(), std::time::Instant::now());
        if let Some(old) = rooms
            .iter_mut()
            .find(|(old, _, _)| old.code == entry.0.code)
        {
            *old = entry;
        } else if rooms.len() < 16 {
            rooms.push(entry);
        }
    }
}

fn reachable_from_internet(ip: Ipv4Addr) -> bool {
    let shared = ip.octets()[0] == 100 && (64..128).contains(&ip.octets()[1]); // carrier-grade NAT
    !(ip.is_private() || ip.is_loopback() || ip.is_link_local() || ip.is_unspecified() || shared)
}

/// Asks the router to forward `port`. Returns the address friends can reach, then keeps it open.
pub async fn open_router_port(
    port: u16,
    result: tokio::sync::watch::Sender<Option<Result<SocketAddrV4, String>>>,
) {
    use igd_next::{PortMappingProtocol::TCP, SearchOptions, aio::tokio::search_gateway};
    const LEASE: u32 = 3600;
    let attempt = async {
        let mut options = SearchOptions::default();
        options.timeout = Some(Duration::from_secs(5));
        let gateway = search_gateway(options).await.map_err(|e| e.to_string())?;
        let external = match gateway.get_external_ip().await.map_err(|e| e.to_string())? {
            std::net::IpAddr::V4(ip) if reachable_from_internet(ip) => ip,
            _ => return Err("the internet provider shares this address".to_string()),
        };
        let probe = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0))
            .await
            .map_err(|e| e.to_string())?;
        probe
            .connect(gateway.addr)
            .await
            .map_err(|e| e.to_string())?;
        let mut local = probe.local_addr().map_err(|e| e.to_string())?;
        local.set_port(port);
        let mut mapped = gateway
            .add_port(TCP, port, local, LEASE, "Gopher64 netplay")
            .await;
        if mapped.is_err() {
            mapped = gateway
                .add_port(TCP, port, local, 0, "Gopher64 netplay")
                .await; // routers that only accept permanent mappings
        }
        mapped.map_err(|e| e.to_string())?;
        Ok((gateway, SocketAddrV4::new(external, port), local))
    };
    match attempt.await {
        Err(error) => {
            let _ = result.send(Some(Err(error)));
        }
        Ok((gateway, address, local)) => {
            let _ = result.send(Some(Ok(address)));
            loop {
                tokio::select! {
                    _ = result.closed() => {
                        let _ = gateway.remove_port(TCP, port).await;
                        return;
                    }
                    _ = tokio::time::sleep(Duration::from_secs(u64::from(LEASE) / 2)) => {
                        let _ = gateway.add_port(TCP, port, local, LEASE, "Gopher64 netplay").await;
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn codes_survive_typing() {
        for _ in 0..50 {
            let code = new_code();
            assert_eq!(parse_invite(&code), Some(Invite::Room(code.clone())));
            let spaced = format!("{}-{}", &code[..4], code[4..].to_lowercase());
            assert_eq!(parse_invite(&spaced), Some(Invite::Room(code.clone())));
            let address = SocketAddrV4::new(Ipv4Addr::from(random_bytes::<4>()), 45064);
            assert_eq!(
                parse_invite(&direct_code(&code, address)),
                Some(Invite::Direct(code, address))
            );
        }
        assert_eq!(
            parse_invite("oil0-1234"),
            Some(Invite::Room("01101234".into()))
        );
        for bad in ["", "ABC", "ABCD-EFGU", "ABCD-EFGHJ", "ÁBCD-EFGH"] {
            assert_eq!(parse_invite(bad), None, "{bad}");
        }
    }

    #[test]
    fn only_the_same_code_opens_a_message() {
        let (one, same, other) = (
            Link::new("AAAA0000", false),
            Link::new("AAAA0000", false),
            Link::new("AAAA0001", false),
        );
        assert_ne!(one.topic, other.topic);
        let mut sent = one.outgoing.subscribe();
        let mut received = same.subscribe();
        one.send(&Packet {
            from: "me".into(),
            to: None,
            body: super::super::lobby::Body::Ask,
        });
        let (_, frame) = sent.try_recv().unwrap();
        assert!(!other.receive(1, &frame));
        assert!(same.receive(1, &frame));
        assert_eq!(received.try_recv().unwrap().from, "me");
        assert!(same.receive(1, &frame), "a repeated frame is valid");
        assert!(received.try_recv().is_err(), "but it is delivered once");
        let mut changed = frame.to_vec();
        *changed.last_mut().unwrap() ^= 1;
        assert!(!same.receive(1, &changed));
    }

    #[test]
    fn relay_clock_is_understood() {
        let date = http_date("Sun, 27 Dec 2026 21:03:10 GMT");
        assert_eq!(date, Some(1_798_405_390));
        assert_eq!(http_date("yesterday"), None);
    }

    #[test]
    fn shared_addresses_are_not_offered() {
        for ip in ["192.168.1.1", "10.0.0.1", "100.64.0.1", "100.127.1.1"] {
            assert!(!reachable_from_internet(ip.parse().unwrap()));
        }
        assert!(reachable_from_internet("100.128.0.1".parse().unwrap()));
        assert!(reachable_from_internet("8.8.8.8".parse().unwrap()));
    }
}
