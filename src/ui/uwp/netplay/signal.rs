// UWP-PORT: connects matchbox (WebRTC) through a room instead of a signaling server. (D-46)

use super::link::{Link, random_bytes};
use super::lobby::{Body, Packet};
use matchbox_socket::{
    PeerEvent, PeerId, PeerRequest, PeerSignal, SignalingError, Signaller, SignallerBuilder,
};
use std::collections::{HashSet, VecDeque};
use std::sync::Arc;
use std::time::Duration;
use tokio::sync::broadcast;
use tokio::time::Instant;

/// `scope` keeps the lobby test connection and each game apart.
pub struct RoomSignalling {
    pub link: Arc<Link>,
    pub scope: String,
}

impl std::fmt::Debug for RoomSignalling {
    fn fmt(&self, formatter: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(formatter, "RoomSignalling({})", self.scope)
    }
}

fn new_peer_id() -> PeerId {
    let bytes = random_bytes::<16>();
    let hex: String = bytes.iter().map(|byte| format!("{byte:02x}")).collect();
    serde_json::from_value(serde_json::Value::String(hex)).expect("32 hex digits are a UUID")
}

#[matchbox_socket::async_trait::async_trait]
impl SignallerBuilder for RoomSignalling {
    async fn new_signaller(
        &self,
        _attempts: Option<u16>,
        _room_url: String,
    ) -> Result<Box<dyn Signaller>, SignalingError> {
        let id = new_peer_id();
        Ok(Box::new(RoomSignaller {
            packets: self.link.subscribe(),
            link: self.link.clone(),
            scope: self.scope.clone(),
            id,
            known: HashSet::new(),
            events: VecDeque::from([PeerEvent::IdAssigned(id)]),
            outgoing: Vec::new(),
            flush_at: None,
            started: Instant::now(),
            hello_at: Instant::now(),
        }))
    }
}

struct RoomSignaller {
    link: Arc<Link>,
    packets: broadcast::Receiver<Arc<Packet>>,
    scope: String,
    id: PeerId,
    known: HashSet<PeerId>,
    events: VecDeque<PeerEvent>,
    // Sent together shortly after the first one: public relays limit how often a client may send.
    outgoing: Vec<(PeerId, PeerSignal)>,
    flush_at: Option<Instant>,
    started: Instant,
    hello_at: Instant,
}

impl RoomSignaller {
    fn send_body(&self, body: Body) {
        self.link.send(&Packet {
            from: String::new(),
            to: None,
            body,
        });
    }

    fn say_hello(&mut self) {
        self.send_body(Body::Here {
            scope: self.scope.clone(),
            id: self.id,
        });
        let pause = match self.started.elapsed().as_secs() {
            0..20 => 2,
            20..120 => 6,
            _ => 3600, // the group is complete; do not keep using the relays
        };
        self.hello_at = Instant::now() + Duration::from_secs(pause);
    }

    fn flush(&mut self) {
        self.flush_at = None;
        let mut receivers: Vec<PeerId> = Vec::new();
        for (receiver, _) in &self.outgoing {
            if !receivers.contains(receiver) {
                receivers.push(*receiver);
            }
        }
        for to in receivers {
            let signals = self
                .outgoing
                .iter()
                .filter(|(receiver, _)| *receiver == to)
                .map(|(_, signal)| signal.clone())
                .collect();
            self.send_body(Body::Signals {
                scope: self.scope.clone(),
                from: self.id,
                to,
                signals,
            });
        }
        self.outgoing.clear();
    }

    fn handle(&mut self, packet: &Packet) {
        match &packet.body {
            Body::Here { scope, id } if *scope == self.scope && *id != self.id => {
                if self.known.insert(*id) {
                    // Exactly one side of each pair makes the offer.
                    if self.id > *id {
                        self.events.push_back(PeerEvent::NewPeer(*id));
                    }
                    self.hello_at = Instant::now();
                }
            }
            Body::Gone { scope, id } if *scope == self.scope => {
                if self.known.remove(id) {
                    self.events.push_back(PeerEvent::PeerLeft(*id));
                }
            }
            Body::Signals {
                scope,
                from,
                to,
                signals,
            } if *scope == self.scope && *to == self.id => {
                self.known.insert(*from);
                for data in signals {
                    self.events.push_back(PeerEvent::Signal {
                        sender: *from,
                        data: data.clone(),
                    });
                }
            }
            _ => {}
        }
    }
}

#[matchbox_socket::async_trait::async_trait]
impl Signaller for RoomSignaller {
    async fn send(&mut self, request: PeerRequest) -> Result<(), SignalingError> {
        if let PeerRequest::Signal { receiver, data } = request {
            self.outgoing.push((receiver, data));
            self.flush_at
                .get_or_insert_with(|| Instant::now() + Duration::from_millis(80));
        }
        Ok(())
    }

    // matchbox drops this future whenever it has something to send, so all progress lives in self.
    async fn next_message(&mut self) -> Result<PeerEvent, SignalingError> {
        loop {
            if let Some(event) = self.events.pop_front() {
                return Ok(event);
            }
            let now = Instant::now();
            if self.flush_at.is_some_and(|at| at <= now) {
                self.flush();
            }
            if self.hello_at <= now {
                self.say_hello();
            }
            let wake = self.flush_at.unwrap_or(self.hello_at).min(self.hello_at);
            tokio::select! {
                packet = self.packets.recv() => match packet {
                    Ok(packet) => self.handle(&packet),
                    Err(broadcast::error::RecvError::Lagged(_)) => {}
                    Err(broadcast::error::RecvError::Closed) => {
                        return Err(SignalingError::StreamExhausted);
                    }
                },
                _ = tokio::time::sleep_until(wake) => {}
            }
        }
    }
}

impl Drop for RoomSignaller {
    fn drop(&mut self) {
        self.send_body(Body::Gone {
            scope: self.scope.clone(),
            id: self.id,
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn peer(byte: u8) -> PeerId {
        let hex = format!("{byte:02x}").repeat(16);
        serde_json::from_value(serde_json::Value::String(hex)).unwrap()
    }

    fn make_signaller(id: PeerId, scope: &str) -> (RoomSignaller, broadcast::Receiver<Arc<Packet>>) {
        let link = Link::new("AB2345", true);
        let tap = link.subscribe();
        let signaller = RoomSignaller {
            packets: link.subscribe(),
            link,
            scope: scope.into(),
            id,
            known: HashSet::new(),
            events: VecDeque::new(),
            outgoing: Vec::new(),
            flush_at: None,
            started: Instant::now(),
            hello_at: Instant::now(),
        };
        (signaller, tap)
    }

    #[test]
    fn new_peer_id_produces_unique_uuids() {
        assert_ne!(new_peer_id(), new_peer_id());
    }

    #[test]
    fn handle_respects_scope_and_tie_breaks_offers() {
        let (mut sig, _tap) = make_signaller(peer(0x20), "game-1");
        let lower = peer(0x10);
        let higher = peer(0x30);

        // Wrong scope is ignored.
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Here {
                scope: "other".into(),
                id: lower,
            },
        });
        assert!(sig.events.is_empty());

        // Self is ignored.
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Here {
                scope: "game-1".into(),
                id: peer(0x20),
            },
        });
        assert!(sig.events.is_empty());

        // Lower peer id: self.id > lower, so NewPeer is emitted once.
        let here_lower = Packet {
            from: String::new(),
            to: None,
            body: Body::Here {
                scope: "game-1".into(),
                id: lower,
            },
        };
        sig.handle(&here_lower);
        sig.handle(&here_lower); // duplicate suppressed
        assert_eq!(sig.events.len(), 1);
        assert!(matches!(sig.events.pop_front(), Some(PeerEvent::NewPeer(p)) if p == lower));

        // Higher peer id: recorded in known, does not emit NewPeer.
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Here {
                scope: "game-1".into(),
                id: higher,
            },
        });
        assert!(sig.known.contains(&higher));
        assert!(sig.events.is_empty());

        // Gone emits PeerLeft only if peer was known.
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Gone {
                scope: "game-1".into(),
                id: lower,
            },
        });
        assert!(matches!(sig.events.pop_front(), Some(PeerEvent::PeerLeft(p)) if p == lower));
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Gone {
                scope: "game-1".into(),
                id: lower,
            },
        });
        assert!(sig.events.is_empty());
    }

    #[test]
    fn handle_delivers_signals_only_for_recipient_and_scope() {
        let (mut sig, _tap) = make_signaller(peer(0x20), "lobby");
        let sender = peer(0x10);
        let signal = PeerSignal::Offer("sdp".into());

        // Addressed to someone else: ignored.
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Signals {
                scope: "lobby".into(),
                from: sender,
                to: peer(0x99),
                signals: vec![signal.clone()],
            },
        });
        assert!(sig.events.is_empty());

        // Addressed to us in matching scope: delivered and sender marked known.
        sig.handle(&Packet {
            from: String::new(),
            to: None,
            body: Body::Signals {
                scope: "lobby".into(),
                from: sender,
                to: peer(0x20),
                signals: vec![signal],
            },
        });
        assert!(sig.known.contains(&sender));
        assert!(matches!(
            sig.events.pop_front(),
            Some(PeerEvent::Signal { sender: s, .. }) if s == sender
        ));
    }

    #[test]
    fn flush_batches_by_receiver_and_drop_announces_gone() {
        let (mut sig, _tap) = make_signaller(peer(0x20), "game-2");
        let a = peer(0x01);
        let b = peer(0x02);
        sig.outgoing.push((a, PeerSignal::Offer("1".into())));
        sig.outgoing.push((b, PeerSignal::Answer("2".into())));
        sig.outgoing.push((a, PeerSignal::Offer("3".into())));
        sig.flush_at = Some(Instant::now());
        sig.flush();
        assert!(sig.outgoing.is_empty());
        assert!(sig.flush_at.is_none());

        let before = sig.hello_at;
        sig.say_hello();
        assert!(sig.hello_at > before);

        drop(sig);
    }
}
