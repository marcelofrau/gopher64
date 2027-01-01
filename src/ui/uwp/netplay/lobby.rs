// UWP-PORT: a netplay room. The host creates it, friends join with a code, and the players connect to
// each other before the game starts, so network problems show up in the room. (D-46)

use super::link::{self, Announcement, Link};
use super::signal::RoomSignalling;
use matchbox_socket::{PeerId, PeerSignal, RtcIceServerConfig, WebRtcSocket, WebRtcSocketBuilder};
use std::collections::{HashMap, VecDeque};
use std::net::SocketAddrV4;
use std::sync::atomic::Ordering;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tokio::sync::{mpsc, watch};

pub const MAX_PLAYERS: usize = 4;
pub const MAX_DELAY: usize = 10;
const LOBBY_SCOPE: &str = "lobby";

pub type CheatSettings = rustc_hash::FxHashMap<String, Option<String>>;

/// The game and every setting that changes how it runs. All players must use the same ones.
#[derive(Clone, Debug, Default, PartialEq, serde::Serialize, serde::Deserialize)]
pub struct Game {
    pub title: String,
    pub crc: String,
    pub hash: String,
    pub overclock: bool,
    pub disable_expansion_pak: bool,
    pub cheats: CheatSettings,
}

#[derive(Clone, Debug, PartialEq, serde::Serialize, serde::Deserialize)]
pub struct MemberInfo {
    pub id: String,
    pub name: String,
}

#[derive(Clone, Debug, serde::Serialize, serde::Deserialize)]
pub struct Room {
    revision: u32,
    host: String,
    game: Game,
    members: Vec<MemberInfo>,
    max: usize,
    internet: bool,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, serde::Serialize, serde::Deserialize)]
pub struct Status {
    ready: bool,
    playing: bool,
    connected: usize,
    worst_ms: u32,
}

#[derive(Clone, Debug, serde::Serialize, serde::Deserialize)]
pub struct Start {
    number: u32,
    players: Vec<String>,
    delay: usize,
}

#[derive(Clone, Debug, serde::Serialize, serde::Deserialize)]
pub enum Body {
    Hello {
        name: String,
        version: String,
    },
    Room(Room),
    Refused(String),
    Status(Status),
    Ask,
    Leave,
    Start(Start),
    // Used by signal.rs
    Here {
        scope: String,
        id: PeerId,
    },
    Gone {
        scope: String,
        id: PeerId,
    },
    Signals {
        scope: String,
        from: PeerId,
        to: PeerId,
        signals: Vec<PeerSignal>,
    },
}

#[derive(Clone, Debug, serde::Serialize, serde::Deserialize)]
pub struct Packet {
    pub from: String,
    pub to: Option<String>,
    pub body: Body,
}

/// Sent straight between players once a second.
#[derive(serde::Serialize, serde::Deserialize)]
enum Direct {
    Ping {
        time: u64,
        member: String,
        revision: u32,
        status: Status,
    },
    Pong {
        time: u64,
    },
}

#[derive(Clone, Copy, Debug, Default, PartialEq, serde::Serialize)]
pub enum Phase {
    #[default]
    Searching, // looking for the host
    Waiting, // the host has to accept this player
    Inside,
    Ended,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, serde::Serialize)]
pub enum Progress {
    #[default]
    Off,
    Trying,
    Ready,
    Failed,
}

#[derive(Clone, Debug, Default, serde::Serialize)]
pub struct MemberView {
    pub id: String,
    pub name: String,
    pub is_self: bool,
    pub is_host: bool,
    pub ready: bool,
    pub ping_ms: Option<u32>,
    /// No connection after a while: one of the two networks probably blocks it.
    pub trouble: bool,
}

/// How to start the emulator for this room.
#[derive(Clone, Debug, serde::Serialize)]
pub struct Launch {
    pub scope: String,
    pub player: usize,
    pub players: usize,
    pub delay: usize,
    pub game: Game,
    pub internet: bool,
}

#[derive(Clone, Debug, Default, serde::Serialize)]
pub struct View {
    pub phase: Phase,
    pub host: bool,
    pub code: String,
    pub internet: Progress,
    pub game: Game,
    pub members: Vec<MemberView>,
    pub pending: Vec<MemberInfo>,
    pub max: usize,
    pub delay: usize,
    pub delay_automatic: bool,
    pub blocker: String,
    pub message: String,
    pub launch: Option<Launch>,
    pub playing: bool,
}

pub enum Command {
    Answer(String, bool),
    Kick(String),
    Delay(Option<usize>),
    Ready(bool),
    Start,
    GameEnded(Option<String>),
    Leave,
}

pub struct HostSetup {
    pub name: String,
    pub game: Game,
    pub max: usize,
    pub internet: bool,
}

pub struct Lobby {
    pub view: Arc<Mutex<View>>,
    pub link: Arc<Link>,
    commands: mpsc::UnboundedSender<Command>,
}

pub fn clean_name(name: &str) -> String {
    let name: String = name
        .chars()
        .filter(|c| c.is_ascii_graphic() || *c == ' ')
        .take(16)
        .collect();
    let name = name.trim();
    if name.is_empty() { "Player" } else { name }.to_string()
}

pub fn version() -> String {
    env!("GIT_DESCRIBE").trim().to_string()
}

/// How players find a direct path. On one network their own addresses are enough; over the internet
/// a STUN server tells each player the address the others see.
pub fn ice_server(internet: bool) -> RtcIceServerConfig {
    const STUN: [&str; 3] = [
        "stun:stun.l.google.com:19302",
        "stun:stun1.l.google.com:19302",
        "stun:stun.cloudflare.com:3478",
    ];
    RtcIceServerConfig {
        urls: if internet {
            STUN.map(String::from).to_vec()
        } else {
            vec![]
        },
        username: None,
        credential: None,
    }
}

impl Lobby {
    /// Must run inside a tokio runtime.
    pub fn host(setup: HostSetup) -> Lobby {
        let code = link::new_code();
        let view = View {
            phase: Phase::Inside,
            host: true,
            code: code.clone(),
            game: setup.game.clone(),
            max: setup.max.clamp(2, MAX_PLAYERS),
            delay_automatic: true,
            internet: if setup.internet {
                Progress::Trying
            } else {
                Progress::Off
            },
            ..Default::default()
        };
        Self::spawn(
            code,
            setup.name,
            view,
            Some(setup.game),
            None,
            setup.internet,
        )
    }

    /// `address` is the one of a room with this code that was found on the local network.
    pub fn join(code: String, address: Option<SocketAddrV4>, name: String) -> Lobby {
        let view = View {
            code: code.clone(),
            internet: if address.is_none() {
                Progress::Trying
            } else {
                Progress::Off
            },
            ..Default::default()
        };
        Self::spawn(code, name, view, None, address, address.is_none())
    }

    fn spawn(
        code: String,
        name: String,
        view: View,
        game: Option<Game>,
        address: Option<SocketAddrV4>,
        relays: bool,
    ) -> Lobby {
        crate::ui::install_default_crypto_provider();
        let link = Link::new(&code, view.host);
        let (commands, receiver) = mpsc::unbounded_channel();
        let id: String = link::random_bytes::<8>()
            .iter()
            .map(|byte| format!("{byte:02x}"))
            .collect();
        let view = Arc::new(Mutex::new(view));
        let room = game.map(|game| {
            let view = view.lock().unwrap_or_else(|e| e.into_inner());
            Room {
                revision: 1,
                host: id.clone(),
                game,
                members: vec![MemberInfo {
                    id: id.clone(),
                    name: clean_name(&name),
                }],
                max: view.max,
                internet: relays,
            }
        });
        let actor = Actor {
            id,
            name: clean_name(&name),
            code,
            hosting: room.is_some(),
            accepted: room.is_some(),
            ready: room.is_some(),
            room,
            link: link.clone(),
            view: view.clone(),
            peers: HashMap::new(),
            statuses: HashMap::new(),
            pending: Vec::new(),
            socket: None,
            socket_started: Instant::now(),
            missing_since: HashMap::new(),
            last_heard: Instant::now(),
            started: Instant::now(),
            clock: Instant::now(),
            delay: None,
            game_number: 0,
            playing: false,
            repeats: Vec::new(),
            message: String::new(),
            retry_after: Duration::from_secs(15),
        };
        tokio::spawn(actor.run(receiver, address, relays));
        Lobby {
            view,
            link,
            commands,
        }
    }

    pub fn command(&self, command: Command) {
        let _ = self.commands.send(command);
    }

    pub fn view(&self) -> View {
        self.view.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }
}

#[derive(Default)]
struct Peer {
    member: Option<String>,
    pings: VecDeque<u32>,
}

impl Peer {
    fn average(&self) -> Option<u32> {
        (!self.pings.is_empty()).then(|| self.pings.iter().sum::<u32>() / self.pings.len() as u32)
    }
}

struct Pending {
    info: MemberInfo,
    seen: Instant,
}

struct Actor {
    id: String,
    name: String,
    code: String,
    hosting: bool,
    accepted: bool,
    ready: bool,
    room: Option<Room>,
    link: Arc<Link>,
    view: Arc<Mutex<View>>,
    peers: HashMap<PeerId, Peer>,
    statuses: HashMap<String, (Status, Instant)>,
    pending: Vec<Pending>,
    socket: Option<WebRtcSocket>,
    socket_started: Instant,
    missing_since: HashMap<String, Instant>,
    last_heard: Instant,
    started: Instant,
    clock: Instant,
    delay: Option<usize>,
    game_number: u32,
    playing: bool,
    repeats: Vec<(Instant, Body)>,
    message: String,
    retry_after: Duration,
}

impl Actor {
    fn send(&self, to: Option<String>, body: Body) {
        self.link.send(&Packet {
            from: self.id.clone(),
            to,
            body,
        });
    }

    async fn run(
        mut self,
        mut commands: mpsc::UnboundedReceiver<Command>,
        address: Option<SocketAddrV4>,
        relays: bool,
    ) {
        let mut packets = self.link.subscribe();
        let mut tasks = tokio::task::JoinSet::new();
        let (announcement, announced) = watch::channel(None);
        let mut port = 0;
        if self.hosting {
            match link::listen().await {
                Ok((listener, chosen)) => {
                    port = chosen;
                    tasks.spawn(link::serve(self.link.clone(), listener));
                    tasks.spawn(link::announce(announced));
                }
                Err(error) => {
                    self.message = format!("The room is not visible on this network: {error}")
                }
            }
        }
        if let Some(address) = address {
            tasks.spawn(link::connect(self.link.clone(), address));
        }
        if relays {
            link::relay_tasks(&self.link, &mut tasks);
        }

        let mut next_second = Instant::now();
        let ended = loop {
            let pause = Duration::from_millis(if self.playing { 50 } else { 5 });
            tokio::select! {
                command = commands.recv() => match command {
                    None | Some(Command::Leave) => break None,
                    Some(command) => self.command(command),
                },
                packet = packets.recv() => {
                    if let Ok(packet) = packet
                        && packet.to.as_ref().is_none_or(|to| *to == self.id)
                        && let Err(reason) = self.packet(&packet)
                    {
                        break Some(reason);
                    }
                }
                _ = tokio::time::sleep(pause) => {}
            }
            self.poll_socket();
            if Instant::now() >= next_second {
                next_second = Instant::now() + Duration::from_secs(1);
                if let Err(reason) = self.every_second() {
                    break Some(reason);
                }
                announcement.send_replace(self.announcement(port));
            }
            let now = Instant::now();
            let due: Vec<Body> = self
                .repeats
                .extract_if(.., |(at, _)| *at <= now)
                .map(|(_, body)| body)
                .collect();
            for body in due {
                self.send(None, body);
            }
            self.publish();
        };

        self.send(None, Body::Leave);
        self.socket = None;
        {
            let mut view = self.view.lock().unwrap_or_else(|e| e.into_inner());
            view.phase = Phase::Ended;
            view.message = ended.unwrap_or_default();
            view.members.clear();
            view.pending.clear();
            view.launch = None;
        }
        // Let the goodbye leave before the connections close.
        tokio::time::sleep(Duration::from_millis(400)).await;
    }

    fn announcement(&self, port: u16) -> Option<Announcement> {
        let room = self.room.as_ref().filter(|_| self.hosting)?;
        (port != 0 && !self.playing).then(|| Announcement {
            app: link::APP.to_string(),
            version: version(),
            code: self.code.clone(),
            host: self.name.clone(),
            game: room.game.title.chars().take(80).collect(),
            players: room.members.len(),
            max: room.max,
            port,
        })
    }

    fn command(&mut self, command: Command) {
        match command {
            Command::Answer(id, accept) => {
                let Some(index) = self.pending.iter().position(|p| p.info.id == id) else {
                    return;
                };
                let info = self.pending.remove(index).info;
                if !accept {
                    self.send(
                        Some(id),
                        Body::Refused("The host did not accept your request.".into()),
                    );
                } else if let Some(room) = &mut self.room
                    && room.members.len() < room.max
                {
                    room.members.push(info);
                    self.room_changed();
                }
            }
            Command::Kick(id) if self.hosting && id != self.id => {
                self.send(
                    Some(id.clone()),
                    Body::Refused("The host removed you from the room.".into()),
                );
                self.remove_member(&id);
            }
            Command::Kick(_) | Command::Leave => {}
            Command::Delay(delay) => self.delay = delay.map(|delay| delay.min(MAX_DELAY)),
            Command::Ready(ready) => {
                if self.ready != ready {
                    self.ready = ready;
                    self.send(None, Body::Status(self.status()));
                }
            }
            Command::Start => {
                if !self.hosting || !self.blocker().is_empty() {
                    return;
                }
                self.game_number += 1;
                let start = Start {
                    number: self.game_number,
                    players: self.members().iter().map(|m| m.id.clone()).collect(),
                    delay: self.current_delay(),
                };
                self.send(None, Body::Start(start.clone()));
                for wait in [400, 1200, 2500] {
                    let at = Instant::now() + Duration::from_millis(wait);
                    self.repeats.push((at, Body::Start(start.clone())));
                }
                self.begin(&start);
            }
            Command::GameEnded(message) => {
                self.playing = false;
                self.repeats.clear();
                self.message = message.unwrap_or_default();
                self.last_heard = Instant::now();
                self.missing_since.clear();
                let now = Instant::now();
                self.statuses.values_mut().for_each(|(_, seen)| *seen = now);
                self.lock_view().launch = None;
            }
        }
    }

    fn lock_view(&self) -> std::sync::MutexGuard<'_, View> {
        self.view.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn begin(&mut self, start: &Start) {
        let Some(player) = start.players.iter().position(|id| *id == self.id) else {
            return;
        };
        let Some(room) = &self.room else { return };
        let launch = Launch {
            scope: format!("game-{}", start.number),
            player,
            players: start.players.len(),
            delay: start.delay,
            game: room.game.clone(),
            internet: room.internet,
        };
        self.message.clear();
        self.playing = true;
        self.lock_view().launch = Some(launch);
    }

    fn members(&self) -> &[MemberInfo] {
        self.room.as_ref().map_or(&[], |room| &room.members)
    }

    fn room_changed(&mut self) {
        if let Some(room) = &mut self.room {
            room.revision += 1;
            let room = room.clone();
            self.send(None, Body::Room(room));
        }
    }

    fn remove_member(&mut self, id: &str) {
        self.pending.retain(|pending| pending.info.id != id);
        self.statuses.remove(id);
        self.missing_since.remove(id);
        if let Some(room) = &mut self.room {
            let before = room.members.len();
            room.members.retain(|member| member.id != id);
            if room.members.len() != before {
                self.room_changed();
            }
        }
    }

    /// Err ends the room for this player with that message.
    fn packet(&mut self, packet: &Packet) -> Result<(), String> {
        if self.hosting {
            self.host_packet(packet);
            return Ok(());
        }
        let from_host = self
            .room
            .as_ref()
            .is_some_and(|room| room.host == packet.from);
        if from_host {
            self.last_heard = Instant::now();
        }
        match &packet.body {
            Body::Room(room) if self.room.is_none() || from_host => {
                if room.host != packet.from || room.members.len() > MAX_PLAYERS {
                    return Ok(());
                }
                self.last_heard = Instant::now();
                let inside = room.members.iter().any(|member| member.id == self.id);
                if self.accepted && !inside {
                    return Err("The host removed you from the room.".into());
                }
                self.accepted = inside;
                self.room = Some(room.clone());
            }
            Body::Refused(reason) if self.room.is_none() || from_host => {
                return Err(reason.chars().take(200).collect());
            }
            Body::Leave if from_host => return Err("The host closed the room.".into()),
            Body::Start(start) if from_host && self.accepted && start.number > self.game_number => {
                self.game_number = start.number;
                self.begin(start);
            }
            Body::Status(status) => {
                self.statuses
                    .insert(packet.from.clone(), (*status, Instant::now()));
            }
            _ => {}
        }
        Ok(())
    }

    fn host_packet(&mut self, packet: &Packet) {
        let from = packet.from.clone();
        let is_member = self.members().iter().any(|member| member.id == from);
        match &packet.body {
            Body::Hello {
                name,
                version: theirs,
            } => {
                let refuse = if is_member {
                    None
                } else if *theirs != version() {
                    Some(format!(
                        "The versions are different. The host has {} and you have {theirs}. Install the same version on both.",
                        version()
                    ))
                } else if self.playing {
                    Some("This room is playing right now. Try again when the game ends.".into())
                } else if self.members().len() >= self.room.as_ref().map_or(0, |room| room.max) {
                    Some("The room is full.".into())
                } else {
                    None
                };
                if let Some(reason) = refuse {
                    self.send(Some(from), Body::Refused(reason));
                    return;
                }
                if !is_member {
                    let now = Instant::now();
                    if let Some(pending) = self.pending.iter_mut().find(|p| p.info.id == from) {
                        pending.seen = now;
                    } else if self.pending.len() < MAX_PLAYERS {
                        self.pending.push(Pending {
                            info: MemberInfo {
                                id: from.clone(),
                                name: clean_name(name),
                            },
                            seen: now,
                        });
                    } else {
                        return;
                    }
                }
                self.send_room(from);
            }
            Body::Ask if is_member => self.send_room(from),
            Body::Status(status) if is_member => {
                self.statuses.insert(from, (*status, Instant::now()));
            }
            Body::Leave => self.remove_member(&from),
            _ => {}
        }
    }

    fn send_room(&self, to: String) {
        if let Some(room) = &self.room {
            self.send(Some(to), Body::Room(room.clone()));
        }
    }

    fn ping_of(&self, member: &str) -> Option<u32> {
        let socket = self.socket.as_ref()?;
        self.peers
            .iter()
            .filter(|(id, peer)| {
                peer.member.as_deref() == Some(member)
                    && socket.connected_peers().any(|p| p == **id)
            })
            .find_map(|(_, peer)| peer.average())
    }

    fn status(&self) -> Status {
        let pings: Vec<u32> = self
            .members()
            .iter()
            .filter(|member| member.id != self.id)
            .filter_map(|member| self.ping_of(&member.id))
            .collect();
        Status {
            ready: self.ready,
            playing: self.playing,
            connected: pings.len(),
            worst_ms: pings.into_iter().max().unwrap_or(0),
        }
    }

    fn current_delay(&self) -> usize {
        self.delay.unwrap_or_else(|| {
            let worst = self
                .statuses
                .values()
                .map(|(status, _)| status.worst_ms)
                .chain([self.status().worst_ms])
                .max()
                .unwrap_or(0);
            // Same rule as upstream: the one-way time in frames, plus one.
            ((f64::from(worst) / 2.0 / (1000.0 / 60.0)).ceil() as usize + 1).min(MAX_DELAY)
        })
    }

    /// Why the host cannot start yet, or an empty string.
    fn blocker(&self) -> String {
        let members = self.members();
        if members.len() < 2 {
            return "Waiting for a friend to join.".into();
        }
        for member in members.iter().filter(|member| member.id != self.id) {
            let status = self
                .statuses
                .get(&member.id)
                .map(|(status, _)| *status)
                .unwrap_or_default();
            if self.ping_of(&member.id).is_none() {
                return format!("Connecting to {}...", member.name);
            }
            if status.playing {
                return format!("{} is still leaving the last game.", member.name);
            }
            if !status.ready {
                return format!("{} is still looking for the game.", member.name);
            }
            if status.connected + 1 < members.len() {
                return format!("{} is still connecting to the others.", member.name);
            }
        }
        String::new()
    }

    fn open_socket(&mut self) {
        let internet = self.room.as_ref().is_some_and(|room| room.internet);
        let builder = WebRtcSocketBuilder::new("room")
            .signaller_builder(Arc::new(RoomSignalling {
                link: self.link.clone(),
                scope: LOBBY_SCOPE.to_string(),
            }))
            .ice_server(ice_server(internet))
            .add_unreliable_channel();
        let (socket, run) = builder.build();
        tokio::spawn(async move {
            let _ = run.await;
        });
        self.peers.clear();
        self.socket = Some(socket);
        self.socket_started = Instant::now();
        // Different on each side, so both do not start over at the same moment.
        self.retry_after =
            Duration::from_millis(14_000 + u64::from(link::random_bytes::<1>()[0]) * 30);
    }

    fn poll_socket(&mut self) {
        let wanted = self.accepted && self.members().len() > 1;
        if !wanted {
            self.socket = None;
            self.peers.clear();
            return;
        }
        if self.socket.is_none() {
            self.open_socket();
        }
        let now = self.clock.elapsed().as_millis() as u64;
        let revision = self.room.as_ref().map_or(0, |room| room.revision);
        let mut heard = Vec::new();
        let Some(socket) = &mut self.socket else {
            return;
        };
        if socket.try_update_peers().is_err() {
            self.socket = None;
            return;
        }
        let Ok(channel) = socket.get_channel_mut(0) else {
            return;
        };
        for (peer, data) in channel.receive() {
            match postcard::from_bytes::<Direct>(&data) {
                Ok(Direct::Ping {
                    time,
                    member,
                    revision,
                    status,
                }) => {
                    if let Ok(reply) = postcard::to_stdvec(&Direct::Pong { time }) {
                        let _ = channel.try_send(reply.into(), peer);
                    }
                    self.peers.entry(peer).or_default().member = Some(member.clone());
                    heard.push((member, revision, status));
                }
                Ok(Direct::Pong { time }) => {
                    let pings = &mut self.peers.entry(peer).or_default().pings;
                    pings.push_back(now.saturating_sub(time) as u32);
                    if pings.len() > 5 {
                        pings.pop_front();
                    }
                }
                Err(_) => {}
            }
        }
        for (member, theirs, status) in heard {
            if !self.members().iter().any(|m| m.id == member) {
                continue;
            }
            let is_host = self.room.as_ref().is_some_and(|room| room.host == member);
            self.statuses.insert(member, (status, Instant::now()));
            if is_host {
                self.last_heard = Instant::now();
                if theirs > revision {
                    self.send(None, Body::Ask);
                }
            }
        }
    }

    fn every_second(&mut self) -> Result<(), String> {
        let status = self.status();
        let time = self.clock.elapsed().as_millis() as u64;
        let revision = self.room.as_ref().map_or(0, |room| room.revision);
        if let Some(socket) = &mut self.socket {
            let connected: Vec<PeerId> = socket.connected_peers().collect();
            if let Ok(channel) = socket.get_channel_mut(0) {
                for peer in connected {
                    let ping = Direct::Ping {
                        time,
                        member: self.id.clone(),
                        revision,
                        status,
                    };
                    if let Ok(data) = postcard::to_stdvec(&ping) {
                        let _ = channel.try_send(data.into(), peer);
                    }
                }
            }
        }
        if self.playing {
            return Ok(());
        }

        let others: Vec<String> = self
            .members()
            .iter()
            .filter(|member| member.id != self.id)
            .map(|member| member.id.clone())
            .collect();
        let missing: Vec<String> = others
            .iter()
            .filter(|id| self.ping_of(id).is_none())
            .cloned()
            .collect();
        self.missing_since.retain(|id, _| missing.contains(id));
        for id in &missing {
            self.missing_since
                .entry(id.clone())
                .or_insert_with(Instant::now);
        }
        if !missing.is_empty()
            && self.socket.is_some()
            && self.socket_started.elapsed() > self.retry_after
        {
            self.socket = None; // poll_socket opens a new one
        }

        let seconds = self.started.elapsed().as_secs();
        if self.hosting {
            self.pending
                .retain(|pending| pending.seen.elapsed() < Duration::from_secs(10));
            let gone: Vec<String> = others
                .into_iter()
                .filter(|id| {
                    let quiet = self.statuses.get(id).map_or_else(
                        || {
                            self.missing_since
                                .get(id)
                                .map_or(Duration::ZERO, Instant::elapsed)
                        },
                        |(_, seen)| seen.elapsed(),
                    );
                    quiet > Duration::from_secs(30)
                })
                .collect();
            for id in gone {
                self.remove_member(&id);
            }
            if !missing.is_empty() && seconds.is_multiple_of(5) {
                self.repeat_room();
            }
            return Ok(());
        }

        if !self.accepted {
            if seconds.is_multiple_of(2) {
                self.send(
                    None,
                    Body::Hello {
                        name: self.name.clone(),
                        version: version(),
                    },
                );
            }
            if self.room.is_none() && seconds > 45 {
                return Err("No answer from the room. Check the code, and ask the host if the room is still open.".into());
            }
        } else if !missing.is_empty() && seconds.is_multiple_of(5) {
            self.send(None, Body::Status(status));
        }
        if self.room.is_some() && self.last_heard.elapsed() > Duration::from_secs(30) {
            return Err("The connection to the host was lost.".into());
        }
        Ok(())
    }

    /// Repeats the current list for players that are not connected directly yet.
    fn repeat_room(&self) {
        if let Some(room) = &self.room {
            self.send(None, Body::Room(room.clone()));
        }
    }

    fn publish(&self) {
        let members = self
            .members()
            .iter()
            .map(|member| {
                let is_self = member.id == self.id;
                let status = self.statuses.get(&member.id).map(|(status, _)| *status);
                MemberView {
                    id: member.id.clone(),
                    name: member.name.clone(),
                    is_self,
                    is_host: self
                        .room
                        .as_ref()
                        .is_some_and(|room| room.host == member.id),
                    ready: if is_self {
                        self.ready
                    } else {
                        status.is_some_and(|s| s.ready)
                    },
                    ping_ms: self.ping_of(&member.id),
                    trouble: self
                        .missing_since
                        .get(&member.id)
                        .is_some_and(|since| since.elapsed() > Duration::from_secs(40)),
                }
            })
            .collect();
        let blocker = if self.hosting {
            self.blocker()
        } else {
            String::new()
        };
        let relays = self.link.relays.load(Ordering::Relaxed);
        let mut view = self.lock_view();
        view.phase = match (&self.room, self.accepted) {
            (None, _) => Phase::Searching,
            (Some(_), false) => Phase::Waiting,
            (Some(_), true) => Phase::Inside,
        };
        view.members = members;
        view.pending = self
            .pending
            .iter()
            .map(|pending| pending.info.clone())
            .collect();
        view.blocker = blocker;
        view.message = self.message.clone();
        view.delay = self.current_delay();
        view.delay_automatic = self.delay.is_none();
        view.playing = self.playing;
        if let Some(room) = &self.room {
            view.game = room.game.clone();
            view.max = room.max;
        }
        if view.internet != Progress::Off {
            view.internet = match relays {
                0 if self.started.elapsed() > Duration::from_secs(20) => Progress::Failed,
                0 => Progress::Trying,
                _ => Progress::Ready,
            };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn setup(internet: bool, max: usize) -> HostSetup {
        HostSetup {
            name: "Host".into(),
            game: Game {
                title: "Alpha Racer".into(),
                crc: "crc".into(),
                hash: "hash".into(),
                ..Default::default()
            },
            max,
            internet,
        }
    }

    async fn wait(lobby: &Lobby, what: &str, seconds: u64, test: impl Fn(&View) -> bool) -> View {
        let started = Instant::now();
        loop {
            let view = lobby.view();
            if test(&view) {
                return view;
            }
            assert!(
                started.elapsed() < Duration::from_secs(seconds),
                "{what}: {view:#?}"
            );
            tokio::time::sleep(Duration::from_millis(20)).await;
        }
    }

    async fn admit(host: &Lobby, guest: &Lobby) {
        let view = wait(host, "request", 30, |view| !view.pending.is_empty()).await;
        wait(guest, "waiting", 30, |view| view.phase == Phase::Waiting).await;
        host.command(Command::Answer(view.pending[0].id.clone(), true));
        wait(guest, "accepted", 30, |view| view.phase == Phase::Inside).await;
        guest.command(Command::Ready(true));
    }

    async fn play(host: &Lobby, guests: &[&Lobby]) {
        use super::super::signal::RoomSignalling;
        let view = wait(host, "can start", 60, |view| view.blocker.is_empty()).await;
        assert_eq!(view.members.len(), guests.len() + 1);
        println!(
            "pings {:?}, delay {}",
            view.members.iter().map(|m| m.ping_ms).collect::<Vec<_>>(),
            view.delay
        );
        host.command(Command::Start);
        let mut sockets = Vec::new();
        for (index, lobby) in std::iter::once(&host).chain(guests).enumerate() {
            let launch = wait(lobby, "launch", 20, |view| view.launch.is_some())
                .await
                .launch
                .unwrap();
            assert_eq!((launch.player, launch.players), (index, guests.len() + 1));
            // The same channels as src/netplay.rs.
            let builder = WebRtcSocketBuilder::new("room")
                .add_unreliable_channel()
                .add_reliable_channel()
                .signaller_builder(Arc::new(RoomSignalling {
                    link: lobby.link.clone(),
                    scope: launch.scope,
                }));
            let (socket, run) = builder.build();
            tokio::spawn(run);
            sockets.push(socket);
        }
        let started = Instant::now();
        loop {
            let mut complete = true;
            for socket in &mut sockets {
                socket.update_peers();
                complete &= socket.connected_peers().count() == guests.len();
            }
            if complete {
                break;
            }
            assert!(
                started.elapsed() < Duration::from_secs(40),
                "game connection"
            );
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        println!("game connected in {} ms", started.elapsed().as_millis());
        let peers: Vec<PeerId> = sockets[0].connected_peers().collect();
        for peer in peers {
            sockets[0]
                .channel_mut(1)
                .send(b"save".to_vec().into(), peer);
        }
        for socket in &mut sockets[1..] {
            let started = Instant::now();
            loop {
                if let Some((_, data)) = socket.channel_mut(1).receive().first() {
                    assert_eq!(&data[..], b"save");
                    break;
                }
                assert!(started.elapsed() < Duration::from_secs(5));
                tokio::time::sleep(Duration::from_millis(5)).await;
            }
        }
        for lobby in std::iter::once(&host).chain(guests) {
            lobby.command(Command::GameEnded(None));
            wait(lobby, "back in the room", 5, |view| {
                !view.playing && view.launch.is_none()
            })
            .await;
        }
    }

    // One test, because the rooms share the discovery port.
    #[tokio::test(flavor = "multi_thread", worker_threads = 4)]
    async fn local_room() {
        let found = link::Found::default();
        tokio::spawn(link::discover(found.clone()));
        let host = Lobby::host(setup(false, 3));
        let code = host.view().code;
        let started = Instant::now();
        let address = loop {
            if let Some((room, ip, _)) = found
                .lock()
                .unwrap()
                .iter()
                .find(|(room, _, _)| room.code == code)
            {
                assert_eq!((room.host.as_str(), room.players, room.max), ("Host", 1, 3));
                break SocketAddrV4::new(*ip, room.port);
            }
            assert!(
                started.elapsed() < Duration::from_secs(10),
                "room not announced"
            );
            tokio::time::sleep(Duration::from_millis(50)).await;
        };
        let invite = link::parse_code(&code).unwrap();
        let ann = Lobby::join(invite.clone(), Some(address), "Ann".into());
        admit(&host, &ann).await;
        let bob = Lobby::join(invite.clone(), Some(address), "Bob".into());
        admit(&host, &bob).await;
        play(&host, &[&ann, &bob]).await;
        play(&host, &[&ann, &bob]).await; // the room stays open for another game

        let late = Lobby::join(invite.clone(), Some(address), "Late".into());
        let view = wait(&late, "full", 10, |view| view.phase == Phase::Ended).await;
        assert_eq!(view.message, "The room is full.");
        bob.command(Command::Leave);
        wait(&host, "Bob left", 10, |view| view.members.len() == 2).await;
        let id = host.view().members[1].id.clone();
        host.command(Command::Kick(id));
        let view = wait(&ann, "removed", 10, |view| view.phase == Phase::Ended).await;
        assert!(view.message.contains("removed"));
        let refused = Lobby::join(invite, Some(address), "No".into());
        let view = wait(&host, "request", 10, |view| !view.pending.is_empty()).await;
        host.command(Command::Answer(view.pending[0].id.clone(), false));
        wait(&refused, "refused", 10, |view| view.phase == Phase::Ended).await;
        host.command(Command::Leave);
        wait(&host, "closed", 5, |view| view.phase == Phase::Ended).await;
    }

    #[tokio::test(flavor = "multi_thread", worker_threads = 4)]
    #[ignore = "uses public Nostr relays and STUN servers"]
    async fn internet_room() {
        let host = Lobby::host(setup(true, 2));
        let view = wait(&host, "relays", 20, |view| view.internet == Progress::Ready).await;
        let guest = Lobby::join(link::parse_code(&view.code).unwrap(), None, "Guest".into());
        let started = Instant::now();
        admit(&host, &guest).await;
        println!("joined in {} ms", started.elapsed().as_millis());
        play(&host, &[&guest]).await;
        println!("relays {}", host.link.relays.load(Ordering::Relaxed));
        host.command(Command::Leave);
        let view = wait(&guest, "closed", 15, |view| view.phase == Phase::Ended).await;
        assert_eq!(view.message, "The host closed the room.");
    }
}

#[cfg(test)]
mod pure_tests {
    use super::*;

    #[test]
    fn clean_name_filters_trims_and_truncates() {
        assert_eq!(clean_name("  Ann  "), "Ann");
        assert_eq!(clean_name(""), "Player");
        assert_eq!(clean_name("   "), "Player");
        assert_eq!(clean_name("\u{1F600}\n\t"), "Player");
        assert_eq!(clean_name("Zoë"), "Zo");
        assert_eq!(clean_name("abcdefghijklmnopqrstuvwxyz"), "abcdefghijklmnop");
    }

    #[test]
    fn ice_servers_only_for_internet_rooms() {
        assert!(ice_server(false).urls.is_empty());
        let internet = ice_server(true);
        assert_eq!(internet.urls.len(), 3);
        assert!(internet.urls.iter().all(|url| url.starts_with("stun:")));
    }

    #[test]
    fn packets_round_trip_through_json() {
        let packet = Packet {
            from: "a".into(),
            to: Some("b".into()),
            body: Body::Hello {
                name: "Ann".into(),
                version: "v1".into(),
            },
        };
        let text = serde_json::to_string(&packet).unwrap();
        let back: Packet = serde_json::from_str(&text).unwrap();
        assert_eq!(back.from, "a");
        assert_eq!(back.to.as_deref(), Some("b"));
        assert!(matches!(back.body, Body::Hello { ref name, .. } if name == "Ann"));
    }

    #[test]
    fn game_equality_covers_every_setting() {
        let a = Game { title: "T".into(), ..Default::default() };
        let mut b = a.clone();
        assert_eq!(a, b);
        b.overclock = true;
        assert_ne!(a, b);
    }

    #[test]
    fn limits_are_sane() {
        assert!(MAX_PLAYERS >= 2 && MAX_DELAY > 0);
        assert_eq!(Phase::default(), Phase::Searching);
        assert_eq!(Progress::default(), Progress::Off);
    }
}
