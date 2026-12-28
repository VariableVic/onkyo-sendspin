// sendspin-onkyo: Sendspin player for the TX-8150. Decodes to S32_LE at the source's own rate and hands it
// to avrshim inside netapp (/tmp/avrpcm.sock). No resampling.
#include "file_persistence_provider.h"
#include "sendspin/client.h"
#include "sendspin/config.h"
#include "sendspin/controller_role.h"
#include "sendspin/metadata_role.h"
#include "sendspin/player_role.h"
#include "sendspin/types.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <string>
#include <arpa/inet.h>
#include <functional>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <ctime>
#include <vector>
namespace sendspin { extern std::atomic<bool> free_running; } // from free-running.patch
using namespace sendspin;

static std::atomic<bool> running{true};
static int64_t now_us() { return SendspinClient::now_us(); } // the library compares our timestamps with this clock

// When does a block the DSP just took finish playing? Counting frames says so exactly, whenever the DSP
// happens to take them (it does so in bursts). Two things need measuring: how much it holds when full,
// and, from that, how far its clock is off the nominal rate.
class DspClock {
	int64_t finish = 0, start = 0, window = 0, lead = 0;
	bool fed = true; // we had more waiting all through this window, so the DSP was kept full
public:
	int64_t holds = 0, moved = 0; // us; moved: total clock correction
	unsigned ran_dry = 0;

	int64_t taken(int64_t dur, int64_t now, bool more) {
		if (!start) start = window = now;
		if (finish < now) { if (finish) ran_dry++; finish = now; }
		finish += dur;
		lead = std::max(lead, finish - now); // the promptest block of the window: the others were only reported late
		fed = fed && more;
		if (now - window >= 1000000) {
			if (!holds) {
				if (fed && now - start >= 3000000) holds = lead;
			} else if (fed) {
				int64_t step = std::clamp<int64_t>((holds - lead) / 4, -1000, 1000);
				finish += step;
				moved += step;
			}
			window = now; lead = 0; fed = true;
		}
		return finish;
	}
};

class ShimSink {
	static constexpr uint32_t BLOCK = 1024;      // frames avrshim takes per write
	std::mutex m; // the connection
	int fd = -1;
	AudioFormat fmt;
	uint32_t limit = 0; // frames written but not yet handed to the DSP: a quarter of a second
	int64_t retry_at = 0;
	std::vector<int32_t> out;
	std::thread reader;
	std::mutex am; // the counters, shared with the reader
	std::condition_variable room;
	uint64_t written = 0, acked = 0; // frames
	bool gone = false;

	// Times every block when the DSP takes it, not when we happen to write the next one.
	void read_acks(int s, uint32_t rate) {
		sched_param sp{};
		sp.sched_priority = 40; // below avrshim's playback thread; this one hardly does anything
		pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
		DspClock dsp;
		int64_t last = 0, gap = 0;
		uint64_t blocks = 0, second = 0;
		uint64_t low = ~0ull, prev = ~0ull, cur = ~0ull; // per second: the last two are the normal emptying at the end
		char b[64];
		for (;;) {
			ssize_t n = recv(s, b, sizeof b, 0);
			if (n < 0 && errno == EINTR) continue;
			ssize_t acks = 0;
			while (acks < n && b[acks] == 'a') acks++; // anything else is the closing statistics line
			int64_t now = now_us();
			bool more = false;
			uint32_t frames = 0;
			{
				std::lock_guard<std::mutex> l(am);
				for (ssize_t i = 0; i < acks; i++) {
					uint32_t f = (uint32_t)std::min<uint64_t>(BLOCK, written - acked);
					acked += f; frames += f;
				}
				more = written - acked >= 2 * BLOCK;
				if (n <= 0 || acks < n) gone = true;
				blocks += acks;
				if (blocks > 100 && !gone) {
					if (blocks * BLOCK / rate != second) { second = blocks * BLOCK / rate; low = std::min(low, prev); prev = cur; cur = ~0ull; }
					cur = std::min(cur, written - acked);
				}
			}
			room.notify_all();
			if (frames) {
				bool known = dsp.holds;
				on_played(frames, dsp.taken((int64_t)frames * 1000000 / rate, now, more));
				if (!known && dsp.holds) fprintf(stderr, "the DSP holds %u ms\n", (unsigned)(dsp.holds / 1000));
				if (blocks > 100) gap = std::max(gap, now - last);
				last = now;
			}
			if (n <= 0 || acks < n) break;
		}
		if (blocks > 100) fprintf(stderr, "stopped after %u s; emptiest buffer %u of %u ms, longest wait for the DSP %u ms, DSP ran dry %u times, clock %+d ppm\n",
			(unsigned)(blocks * BLOCK / rate), (unsigned)(low == ~0ull ? 0 : low * 1000 / rate), (unsigned)(limit * 1000ull / rate), (unsigned)(gap / 1000), dsp.ran_dry, (int)(-dsp.moved * (int64_t)rate / (int64_t)(blocks * BLOCK)));
	}

	void close_locked() {
		if (fd < 0) return;
		shutdown(fd, SHUT_RDWR);
		reader.join();
		close(fd);
		fd = -1;
	}
	bool open_locked(const AudioFormat &f) {
		if (now_us() < retry_at) return false;
		retry_at = now_us() + 1000000;
		sockaddr_un a{};
		a.sun_family = AF_UNIX;
		strcpy(a.sun_path, "/tmp/avrpcm.sock");
		int s = socket(AF_UNIX, SOCK_STREAM, 0);
		struct { char magic[4]; uint32_t rate; } h = {{'O', 'A', 'P', '2'}, f.sample_rate};
		timeval t{4, 0}; // avrshim may still be finishing the previous connection
		char k = '?';
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
		if (s < 0 || connect(s, (sockaddr *)&a, sizeof a) < 0 || send(s, &h, sizeof h, MSG_NOSIGNAL) != sizeof h || recv(s, &k, 1, 0) != 1 || k != 'K') {
			fprintf(stderr, "receiver not available: %s\n", k == 'B' ? "in use by another source" : k == '?' ? strerror(errno) : std::string(1, k).c_str());
			if (s >= 0) close(s);
			return false;
		}
		fprintf(stderr, "playing %u Hz, %u bit\n", (unsigned)f.sample_rate, f.bits_per_sample);
		t = {0, 0};
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
		limit = std::max(f.sample_rate / 4, 12 * BLOCK);
		int size = (int)limit * 8 * 2; // root may go past the system's limit; twice for the kernel's own overhead
		setsockopt(s, SOL_SOCKET, SO_SNDBUFFORCE, &size, sizeof size);
		fd = s; fmt = f; written = acked = 0; gone = false; retry_at = 0;
		reader = std::thread(&ShimSink::read_acks, this, s, f.sample_rate);
		return true;
	}
public:
	std::function<void(uint32_t, int64_t)> on_played;

	size_t write(std::span<const uint8_t> pcm, const AudioFormat &f, uint32_t timeout_ms) {
		std::lock_guard<std::mutex> l(m);
		if (fd >= 0 && !(f == fmt)) close_locked(); // avrshim plays what it has, then reopens at the new rate
		if (fd < 0 && !open_locked(f)) { usleep(timeout_ms * 1000); return 0; }
		const unsigned bytes = (f.bits_per_sample + 7) / 8, ch = f.channels;
		size_t frames;
		{
			std::unique_lock<std::mutex> al(am);
			room.wait_for(al, std::chrono::milliseconds(timeout_ms), [&] { return gone || written - acked < limit; });
			if (gone) {
				al.unlock();
				fprintf(stderr, "receiver closed the connection\n");
				close_locked();
				return 0;
			}
			if (written - acked >= limit) return 0;
			frames = std::min<size_t>(pcm.size() / (bytes * ch), limit - (written - acked));
			written += frames; // before sending, so an acknowledgement never comes first
		}
		out.resize(frames * 2);
		const uint8_t *s = pcm.data();
		for (size_t i = 0; i < frames; i++, s += bytes * ch)
			for (unsigned c = 0; c < 2; c++) {
				const uint8_t *q = s + (ch > 1 ? c * bytes : 0);
				uint32_t v = 0;
				for (unsigned b = 0; b < bytes; b++) v |= (uint32_t)q[b] << (8 * (4 - bytes + b));
				out[2 * i + c] = (int32_t)v;
			}
		const char *p = (const char *)out.data();
		for (size_t n = frames * 8; n;) { // the credit above keeps this from blocking for long
			ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) { fprintf(stderr, "receiver closed the connection\n"); close_locked(); return 0; }
			p += w; n -= w;
		}
		return frames * bytes * ch;
	}
	void stop() { std::lock_guard<std::mutex> l(m); close_locked(); }
};

// The receiver's own volume, mute, power and input over eISCP. Used from the main loop only.
class Receiver {
	int fd = -1, power = -1, sent = -1;
	int64_t retry_at = 0, wake_until = 0, menu_until = 0, browse_until = 0, chosen_until = 0;
	std::string in, input;
	void put(const char *cmd) {
		if (fd < 0) return;
		std::string m = std::string("!1") + cmd + "\r";
		unsigned char h[16] = {'I', 'S', 'C', 'P', 0, 0, 0, 16, 0, 0, 0, (unsigned char)m.size(), 1, 0, 0, 0};
		m.insert(0, (const char *)h, 16);
		if (send(fd, m.data(), m.size(), MSG_NOSIGNAL) != (ssize_t)m.size()) drop();
	}
	void drop() { if (fd >= 0) close(fd); fd = -1; in.clear(); power = sent = -1; input.clear(); }
	void got(const std::string &c) {
		std::string v = c.substr(3);
		if (c.compare(0, 3, "NLT") == 0 || c.compare(0, 3, "NLS") == 0 || c.compare(0, 3, "NCP") == 0) // someone is in a menu
			browse_until = now_us() + (now_us() < chosen_until ? 1500000 : 8000000);
		if (c.compare(0, 3, "MVL") == 0 && isxdigit(v[0])) {
			int u = std::stoi(v.substr(0, 2), nullptr, 16);
			if (u != sent) on_volume((uint8_t)std::min(100, (u * 100 + max / 2) / max));
			sent = -1;
		} else if (c.compare(0, 3, "AMT") == 0 && isxdigit(v[0])) on_mute(v[1] == '1');
		else if (c.compare(0, 3, "PWR") == 0) power = v[1] == '1';
		else if (c.compare(0, 3, "SLI") == 0) input = v.substr(0, 2);
		else if (c.compare(0, 5, "NLT04") == 0) { // our entry in the NET menu (it was Pandora's) is opened
			if (now_us() >= menu_until && on_menu) on_menu();
			menu_until = now_us() + 15000000;
		} else if (c.compare(0, 3, "NCP") == 0 && now_us() < menu_until) { // Pandora's "not available": back to the menu
			put("NTCRETURN");
			menu_until = 0;
			chosen_until = now_us() + 4000000;
			browse_until = now_us() + 1500000; // the title may come back soon
		}
	}
public:
	int max = 80; // receiver volume at 100 %: 80 is its own maximum
	std::function<void(uint8_t)> on_volume;
	std::function<void(bool)> on_mute;
	std::function<void()> on_menu;
	void volume(int pct) { char b[8]; sent = (pct * max + 50) / 100; snprintf(b, sizeof b, "MVL%02X", sent); put(b); }
	void mute(bool m) { put(m ? "AMT01" : "AMT00"); }
	bool showing() const { return power == 1 && input == "2B" && now_us() >= browse_until; } // the display is ours
	bool off() const { return power == 0 && now_us() >= wake_until; } // switched off, and not just being switched on by us
	void wake() { wake_until = now_us() + 15000000; } // music starts: on, and the network input
	void loop() {
		if (fd < 0) {
			if (now_us() < retry_at) return;
			retry_at = now_us() + 10000000;
			sockaddr_in a{};
			a.sin_family = AF_INET; a.sin_port = htons(60128); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			int s = socket(AF_INET, SOCK_STREAM, 0);
			if (s < 0 || connect(s, (sockaddr *)&a, sizeof a) < 0) { if (s >= 0) close(s); return; }
			fd = s;
			for (const char *q : {"PWRQSTN", "SLIQSTN", "MVLQSTN", "AMTQSTN"}) { put(q); usleep(50000); }
		}
		char b[2048];
		ssize_t n;
		while (fd >= 0 && (n = recv(fd, b, sizeof b, MSG_DONTWAIT)) >= 0) { if (!n) return drop(); in.append(b, n); }
		for (size_t p; (p = in.find("ISCP")) != std::string::npos && in.size() >= p + 16;) {
			const unsigned char *h = (const unsigned char *)in.data() + p;
			size_t len = (size_t)h[8] << 24 | h[9] << 16 | h[10] << 8 | h[11];
			if (len > 200000) return drop();
			if (in.size() < p + 16 + len) break;
			std::string m = in.substr(p + 16, len);
			in.erase(0, p + 16 + len);
			if (m.size() >= 7 && m[0] == '!') got(m.substr(2));
		}
		if (now_us() < wake_until) {
			if (power == 0) { put("PWR01"); power = -1; }
			else if (power == 1 && !input.empty()) { if (input != "2B") put("SLI2B"); wake_until = 0; }
		}
	}
};

// Title, artist, album and time to avrshim, which draws them on the receiver's display (shim/fldisplay.h).
class Display : public MetadataRoleListener {
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0), id = 0, last_status = 2;
	int64_t next = 0;
	std::string text; // the three lines
	uint32_t track = 0, speed = 0;
	bool shown = false;
	void put(const std::string &d) {
		sockaddr_un a{};
		a.sun_family = AF_UNIX;
		strcpy(a.sun_path, "/tmp/avrmeta.sock");
		sendto(fd, d.data(), d.size(), 0, (sockaddr *)&a, sizeof a); // no older shim there, or it is busy: the next second will do
	}
	static std::string line(const std::optional<std::string_view> &v) {
		std::string s(v ? v->substr(0, 200) : "");
		if (s.size() == 200) while (!s.empty() && ((unsigned char)s.back() & 0xc0) == 0x80) s.pop_back(); // no half characters
		if (s.size() > 190 && (unsigned char)s.back() >= 0xc0) s.pop_back();
		for (char &c : s) if ((unsigned char)c < 32 || c == 127) c = ' ';
		return s;
	}
public:
	void on_track_metadata(const TrackMetadata &m) override {
		std::string t = line(m.title) + "\n" + line(m.artist) + "\n" + line(m.album);
		if (t != text) { text = t; id++; fprintf(stderr, "track: %s\n", line(m.title).c_str()); }
		track = m.track.value_or(0);
		speed = m.progress ? m.progress->playback_speed : 0;
		next = 0;
	}
	void on_metadata_clear() override { text.clear(); }
	void loop(const MetadataRole &role, const Receiver &r, bool playing) {
		bool showing = r.showing() && text.size() > 2;
		if (shown && !showing) { shown = false; put("3 0 0 0 0\n\n\n"); } // someone is in a menu: give the display back at once
		int status = playing ? 0 : speed == 0 ? 1 : 2;
		if (!showing || (status && status == last_status) || (status == last_status && now_us() < next)) return;
		last_status = status;
		next = now_us() + 1000000;
		shown = status == 0;
		char h[80];
		snprintf(h, sizeof h, "%d %u %u %u %d\n", status, std::min(role.get_track_progress_ms() / 1000, 65535u), std::min(role.get_track_duration_ms() / 1000, 65535u), std::min(track, 65535u), id);
		std::string d = h + text;
		put(d);
	}
};

// Everything on stderr, the library's lines too, goes to stdout with the time in front.
static void stamp_log() {
	int p[2];
	if (pipe(p) < 0) return;
	dup2(p[1], 2);
	close(p[1]);
	setvbuf(stderr, nullptr, _IOLBF, 1024);
	std::thread([fd = p[0]] {
		FILE *in = fdopen(fd, "r");
		char l[600];
		while (in && fgets(l, sizeof l, in)) {
			time_t t = time(nullptr);
			tm b;
			gmtime_r(&t, &b);
			printf("%02d:%02d:%02d %s", b.tm_hour, b.tm_min, b.tm_sec, l);
			fflush(stdout);
		}
	}).detach();
}

static std::string safe(std::string_view s) { std::string r(s); for (char &c : r) if ((unsigned char)c < 32 || c == 127) c = '?'; return r; }

int main(int argc, char **argv)
{
	std::string mac, url, dir = "/tmp/avr", name = "Onkyo TX-8150";
	bool pair = false, strict = false;
	int max = 80;
	LogLevel level = LogLevel::WARN;
	for (int o; (o = getopt(argc, argv, "u:d:n:m:a:psv")) != -1;)
		if (o == 'u') url = optarg;
		else if (o == 'd') dir = optarg;
		else if (o == 'n') name = optarg;
		else if (o == 'm') max = std::clamp(atoi(optarg), 1, 100);
		else if (o == 'a') mac = optarg;
		else if (o == 'p') pair = true;
		else if (o == 's') strict = true;
		else if (o == 'v') level = LogLevel::DEBUG;
		else url.clear(), optind = argc;
	if (url.empty()) {
		fprintf(stderr, "usage: %s -u ws://<Music Assistant>:8927/sendspin [-p accept pairing] [-s correct for clock drift when playing alone too] [-d state dir] [-n name] [-m receiver volume at 100%%, default 80] [-a MAC address to report] [-v]\n", argv[0]);
		return 2;
	}
	std::signal(SIGINT, [](int) { running = false; });
	std::signal(SIGTERM, [](int) { running = false; });
	stamp_log();
	SendspinClient::set_log_level(level);
	setpriority(PRIO_PROCESS, 0, -10); // like netapp; threads started later inherit it

	SendspinClientConfig c;
	c.name = name;
	c.product_name = "TX-8150";
	c.manufacturer = "Onkyo";
	if (!mac.empty()) c.mac_address = mac; // the one AirPlay shows, so Music Assistant sees one device
	c.pairing_code_out_channels = {SendspinPairingCodeChannel::DISPLAY};
	c.pairing_code_formats = {SendspinPairingCodeFormat::DIGITS};
	c.accept_inbound_connections = false;
	FilePersistenceProvider store(dir + "/sendspin.json");
	SendspinClient client(std::move(c));
	client.set_persistence_provider(&store);

	PlayerRoleConfig pc;
	for (auto codec : {SendspinCodecFormat::FLAC, SendspinCodecFormat::PCM})
		for (uint32_t rate : {44100u, 48000u, 88200u, 96000u, 176400u, 192000u})
			for (uint8_t bits : {24, 16}) pc.audio_formats.push_back({codec, 2, rate, bits});
	pc.audio_buffer_capacity = 3000000;
	pc.min_buffer_ms = 1000;
	pc.required_lead_time_ms = 600; // fills the quarter second above before the first chunk is due
	auto &player = client.add_player(std::move(pc));
	player.set_volume_adjustable(true); // these work the receiver's own volume, the samples stay as they are
	player.set_mute_adjustable(true);
	player.set_output_delay_adjustable(true);
	Receiver recv;
	recv.max = max;
	recv.on_volume = [&](uint8_t v) { player.update_volume(v); };
	recv.on_mute = [&](bool m) { player.update_muted(m); };

	auto &control = client.add_controller();
	MetadataRoleConfig mc;
	mc.artwork_url = mc.album_artist = false;
	auto &metadata = client.add_metadata(mc);
	Display display;
	metadata.set_listener(&display);

	ShimSink sink;
	sink.on_played = [&](uint32_t n, int64_t t) { player.notify_audio_played(n, t); };
	struct Play : PlayerRoleListener {
		ShimSink &s;
		Receiver &r;
		bool streaming = false;
		Play(ShimSink &x, Receiver &y) : s(x), r(y) {}
		void on_stream_start() override { streaming = true; r.wake(); }
		void on_volume_changed(uint8_t v) override { r.volume(v); }
		void on_mute_changed(bool m) override { r.mute(m); }
		size_t on_audio_output(std::span<const uint8_t> p, const AudioFormat &f, uint32_t t) override { return s.write(p, f, t); }
		void on_stream_end() override { streaming = false; s.stop(); }
	} play(sink, recv);
	recv.on_menu = [&] {
		if (play.streaming) { fprintf(stderr, "chosen in the NET menu, already playing\n"); return; }
		bool ok = control.send_command({.command = SendspinControllerCommand::PLAY});
		fprintf(stderr, "chosen in the NET menu, %s\n", ok ? "asked the server to play" : "but the server takes no play command now");
	};
	struct Events : SendspinClientListener {
		SendspinClient &c; bool pair, strict; std::string own;
		Events(SendspinClient &x, bool p, bool s, std::string n) : c(x), pair(p), strict(s), own(std::move(n)) {}
		// The server does not say who else is in the group. But it is named after its first member, or by the server,
		// so another name than ours means company.
		void on_group_state(const GroupState &g) override {
			if (!g.group_name) return;
			bool alone = !strict && !own.empty() && *g.group_name == std::string_view(own).substr(0, 64);
			if (alone != free_running) fprintf(stderr, "group \"%s\": %s\n", safe(*g.group_name).c_str(), alone ? "playing alone, samples stay as they are" : "in sync with the group");
			free_running = alone;
		}
		std::atomic<bool> window{false};
		void on_paired(std::string_view) override { fprintf(stderr, "paired\n"); }
		void on_pairing_aborted(std::string_view, SendspinPairAbortReason r) override { fprintf(stderr, "pairing failed (%d)\n", (int)r); }
		void on_pairing_code(std::string_view code, SendspinPairingCodeFormat) override { fprintf(stderr, "\npairing code: %s\n\n", safe(code).c_str()); }
		void on_open_pairing_window() override { if (pair) window = true; else fprintf(stderr, "pairing asked for; start with -p to accept it\n"); }
	} events(client, pair, strict, name);
	struct Net : SendspinNetworkProvider { bool is_network_ready() override { return true; } } net;
	player.set_listener(&play);
	client.set_listener(&events);
	client.set_network_provider(&net);
	if (!client.start()) { fprintf(stderr, "cannot start\n"); return 1; }
	fprintf(stderr, "client_id: %s\n", client.client_id().c_str());

	int64_t next = 0;
	bool was = false, told_off = false;
	while (running) {
		client.loop();
		recv.loop();
		display.loop(metadata, recv, play.streaming);
		if (!play.streaming || !recv.off()) told_off = false;
		else if (!told_off) { // or the server plays on for hours to a receiver that is off
			told_off = true;
			bool ok = control.send_command({.command = SendspinControllerCommand::PAUSE}) || control.send_command({.command = SendspinControllerCommand::STOP});
			fprintf(stderr, "receiver is off, %s\n", ok ? "asked the server to pause" : "but the server takes no pause command now");
		}
		if (events.window.exchange(false)) client.confirm_pairing_window();
		bool is = client.is_connected();
		if (is != was) fprintf(stderr, "%s\n", is ? "connected" : "disconnected");
		if (was && !is) next = now_us() + 5000000;
		was = is;
		if (!is && now_us() >= next) { client.connect_to(url); next = now_us() + 15000000; }
		usleep(10000);
	}
	client.stop();
	sink.stop();
	fflush(stderr);
	usleep(200000); // the last lines
	_exit(0); // a normal exit would wait forever for the log thread, which is reading
}
