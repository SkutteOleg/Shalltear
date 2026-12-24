package dev.shalltear.network;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.cert.Certificate;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import javax.net.ssl.HostnameVerifier;
import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.KeyManagerFactory;
import javax.net.ssl.SNIHostName;
import javax.net.ssl.SNIServerName;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLEngine;
import javax.net.ssl.SSLEngineResult;
import javax.net.ssl.SSLException;
import javax.net.ssl.SSLParameters;
import javax.net.ssl.TrustManager;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

public final class NetworkBridge {
	// must match TLSBackend::Step in TLSBackend.h
	static final int STEP_PENDING = 0;
	static final int STEP_OPEN = 1;
	static final int STEP_CLOSED = 2;
	static final int STEP_FAILED = 3;

	private NetworkBridge() {
	}

	public static final class Transfer {
		HttpURLConnection connection;
		InputStream body;
		volatile boolean aborted;
	}

	public static Transfer transfer() {
		return new Transfer();
	}

	public static void open(Transfer transfer, String address, String method, String[] headers, byte[] body, int timeoutMillis,
		int maxRedirects) throws IOException {
		URL url = new URL(address);
		String verb = method;
		byte[] payload = body;
		for (int redirects = 0;; ++redirects) {
			if (transfer.aborted) {
				throw new IOException("cancelled");
			}
			String protocol = url.getProtocol();
			if (!protocol.equals("http") && !protocol.equals("https")) {
				throw new IOException("unsupported protocol " + protocol);
			}
			HttpURLConnection connection = (HttpURLConnection) url.openConnection();
			transfer.connection = connection;
			connection.setInstanceFollowRedirects(false);
			connection.setConnectTimeout(timeoutMillis);
			connection.setReadTimeout(timeoutMillis);
			connection.setRequestMethod(verb);
			connection.setRequestProperty("User-Agent", "Shalltear");
			for (int at = 0; at + 1 < headers.length; at += 2) {
				connection.setRequestProperty(headers[at], headers[at + 1]);
			}
			if (payload != null && !verb.equals("GET") && !verb.equals("HEAD")) {
				// dropped kept connection retried only with a buffered body
				connection.setDoOutput(true);
				try (OutputStream out = connection.getOutputStream()) {
					out.write(payload);
				}
			}
			int status = connection.getResponseCode();
			String location = connection.getHeaderField("Location");
			boolean redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
			if (!redirect || location == null || maxRedirects == 0 || transfer.aborted) {
				return;
			}
			if (redirects >= maxRedirects) {
				throw new IOException("more than " + maxRedirects + " redirect(s)");
			}
			if (!drain(connection)) {
				connection.disconnect();
			}
			url = new URL(url, location);
			if (status == 303 || ((status == 301 || status == 302) && verb.equals("POST"))) {
				verb = "GET";
				payload = null;
			}
		}
	}

	// connection pooled only after body is read
	static boolean drain(HttpURLConnection connection) {
		try (InputStream body = connection.getInputStream()) {
			byte[] skipped = new byte[8192];
			for (int left = 64 * 1024; left > 0;) {
				int read = body.read(skipped);
				if (read < 0) {
					return true;
				}
				left -= read;
			}
		} catch (IOException ignored) {
			return false;
		}
		return false;
	}

	public static int status(Transfer transfer) throws IOException {
		return transfer.connection.getResponseCode();
	}

	public static String[] headers(Transfer transfer) {
		List<String> pairs = new ArrayList<>();
		for (Map.Entry<String, List<String>> entry : transfer.connection.getHeaderFields().entrySet()) {
			if (entry.getKey() == null) {
				continue;
			}
			for (String value : entry.getValue()) {
				pairs.add(entry.getKey());
				pairs.add(value);
			}
		}
		return pairs.toArray(new String[0]);
	}

	public static String finalAddress(Transfer transfer) {
		return transfer.connection.getURL().toString();
	}

	public static long contentLength(Transfer transfer) {
		return transfer.connection.getContentLengthLong();
	}

	public static int read(Transfer transfer, byte[] buffer) throws IOException {
		if (transfer.body == null) {
			HttpURLConnection connection = transfer.connection;
			InputStream stream = connection.getResponseCode() >= 400 ? connection.getErrorStream() : connection.getInputStream();
			if (stream == null) {
				return -1;
			}
			transfer.body = stream;
		}
		return transfer.body.read(buffer);
	}

	public static void abort(Transfer transfer) {
		transfer.aborted = true;
		HttpURLConnection connection = transfer.connection;
		if (connection != null) {
			connection.disconnect();
		}
	}

	public static void close(Transfer transfer) {
		try {
			if (transfer.body != null) {
				transfer.body.close();
			}
		} catch (IOException ignored) {
			// stream dropped either way
		}
		if (transfer.connection != null) {
			transfer.connection.disconnect();
		}
	}

	static final class Recorder implements X509TrustManager {
		volatile X509Certificate[] chain = new X509Certificate[0];
		volatile String authType = "";

		@Override
		public void checkClientTrusted(X509Certificate[] certificates, String type) {
			chain = certificates;
			authType = type;
		}

		@Override
		public void checkServerTrusted(X509Certificate[] certificates, String type) {
			chain = certificates;
			authType = type;
		}

		@Override
		public X509Certificate[] getAcceptedIssuers() {
			return new X509Certificate[0];
		}
	}

	public static final class Session {
		final SSLEngine engine;
		final Recorder recorder;
		ByteBuffer netIn;
		ByteBuffer plain;
		ByteBuffer netOut;
		final ByteArrayOutputStream rawOut = new ByteArrayOutputStream();
		final ByteArrayOutputStream plainOut = new ByteArrayOutputStream();
		String error = "";
		boolean failed;
		boolean closed;

		Session(SSLEngine engine, Recorder recorder) {
			this.engine = engine;
			this.recorder = recorder;
			int packet = engine.getSession().getPacketBufferSize();
			int application = engine.getSession().getApplicationBufferSize();
			netIn = ByteBuffer.allocate(packet);
			plain = ByteBuffer.allocate(application);
			netOut = ByteBuffer.allocate(packet);
		}

		public int advance(byte[] raw) {
			if (failed) {
				return STEP_FAILED;
			}
			netIn = ensure(netIn, raw.length);
			netIn.put(raw);
			netIn.flip();
			try {
				pump();
			} catch (SSLException e) {
				fail(e);
			} finally {
				netIn.compact();
			}
			return step();
		}

		public boolean encrypt(byte[] data) {
			if (failed || closed) {
				return false;
			}
			ByteBuffer source = ByteBuffer.wrap(data);
			try {
				while (source.hasRemaining()) {
					netOut.clear();
					SSLEngineResult result = engine.wrap(source, netOut);
					if (result.getStatus() == SSLEngineResult.Status.BUFFER_OVERFLOW) {
						netOut = ByteBuffer.allocate(netOut.capacity() * 2);
						continue;
					}
					drain(netOut, rawOut);
					if (result.getStatus() == SSLEngineResult.Status.CLOSED) {
						closed = true;
						return false;
					}
				}
			} catch (SSLException e) {
				fail(e);
				return false;
			}
			return true;
		}

		public void shutdown() {
			engine.closeOutbound();
			try {
				while (!engine.isOutboundDone()) {
					netOut.clear();
					SSLEngineResult result = engine.wrap(ByteBuffer.allocate(0), netOut);
					drain(netOut, rawOut);
					if (result.bytesProduced() == 0) {
						break;
					}
				}
			} catch (SSLException e) {
				fail(e);
			}
		}

		public byte[] takeRaw() {
			byte[] bytes = rawOut.toByteArray();
			rawOut.reset();
			return bytes;
		}

		public byte[] takePlain() {
			byte[] bytes = plainOut.toByteArray();
			plainOut.reset();
			return bytes;
		}

		public String error() {
			return error;
		}

		public byte[] peerHash() {
			X509Certificate[] chain = recorder.chain;
			if (chain.length == 0) {
				return null;
			}
			try {
				return MessageDigest.getInstance("SHA-256").digest(chain[0].getEncoded());
			} catch (Exception e) {
				return null;
			}
		}

		public String validate(String host) {
			X509Certificate[] chain = recorder.chain;
			if (chain.length == 0) {
				return "server sent no certificate";
			}
			HostnameVerifier verifier = HttpsURLConnection.getDefaultHostnameVerifier();
			if (!verifier.verify(host, engine.getSession())) {
				return "certificate isn't for " + host;
			}
			try {
				TrustManagerFactory factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
				factory.init((KeyStore) null);
				X509TrustManager system = null;
				for (TrustManager manager : factory.getTrustManagers()) {
					if (manager instanceof X509TrustManager) {
						system = (X509TrustManager) manager;
						break;
					}
				}
				if (system == null) {
					return "no system trust manager";
				}
				String type = recorder.authType.isEmpty() ? chain[0].getPublicKey().getAlgorithm() : recorder.authType;
				system.checkServerTrusted(chain, type);
			} catch (Exception e) {
				return "certificate rejected: " + e.getMessage();
			}
			return null;
		}

		private void pump() throws SSLException {
			for (;;) {
				SSLEngineResult.HandshakeStatus handshake = engine.getHandshakeStatus();
				if (handshake == SSLEngineResult.HandshakeStatus.NEED_TASK) {
					Runnable task;
					while ((task = engine.getDelegatedTask()) != null) {
						task.run();
					}
					continue;
				}
				if (handshake == SSLEngineResult.HandshakeStatus.NEED_WRAP) {
					netOut.clear();
					SSLEngineResult result = engine.wrap(ByteBuffer.allocate(0), netOut);
					if (result.getStatus() == SSLEngineResult.Status.BUFFER_OVERFLOW) {
						netOut = ByteBuffer.allocate(netOut.capacity() * 2);
						continue;
					}
					drain(netOut, rawOut);
					if (result.getStatus() == SSLEngineResult.Status.CLOSED) {
						closed = true;
						return;
					}
					continue;
				}
				if (!netIn.hasRemaining()) {
					return;
				}
				plain.clear();
				SSLEngineResult result = engine.unwrap(netIn, plain);
				switch (result.getStatus()) {
				case BUFFER_UNDERFLOW:
					return;
				case BUFFER_OVERFLOW:
					plain = ByteBuffer.allocate(plain.capacity() * 2);
					continue;
				case CLOSED:
					drain(plain, plainOut);
					closed = true;
					return;
				default:
					drain(plain, plainOut);
					if (result.bytesConsumed() == 0 && result.bytesProduced() == 0
						&& engine.getHandshakeStatus() == SSLEngineResult.HandshakeStatus.NOT_HANDSHAKING) {
						return;
					}
					break;
				}
			}
		}

		private int step() {
			if (failed) {
				return STEP_FAILED;
			}
			if (closed) {
				return STEP_CLOSED;
			}
			SSLEngineResult.HandshakeStatus handshake = engine.getHandshakeStatus();
			boolean handshaking = handshake != SSLEngineResult.HandshakeStatus.NOT_HANDSHAKING
				&& handshake != SSLEngineResult.HandshakeStatus.FINISHED;
			return handshaking ? STEP_PENDING : STEP_OPEN;
		}

		private void fail(Exception e) {
			failed = true;
			error = e.getMessage() != null ? e.getMessage() : e.toString();
		}

		private static ByteBuffer ensure(ByteBuffer buffer, int more) {
			if (buffer.remaining() >= more) {
				return buffer;
			}
			ByteBuffer grown = ByteBuffer.allocate(buffer.position() + more);
			buffer.flip();
			grown.put(buffer);
			return grown;
		}

		private static void drain(ByteBuffer buffer, ByteArrayOutputStream out) {
			buffer.flip();
			byte[] bytes = new byte[buffer.remaining()];
			buffer.get(bytes);
			out.write(bytes, 0, bytes.length);
		}
	}

	public static Session client(String serverName) throws Exception {
		Recorder recorder = new Recorder();
		SSLContext context = SSLContext.getInstance("TLS");
		context.init(null, new TrustManager[] {recorder}, null);
		SSLEngine engine = context.createSSLEngine(serverName, 443);
		engine.setUseClientMode(true);
		if (!serverName.isEmpty() && !Character.isDigit(serverName.charAt(serverName.length() - 1)) && serverName.indexOf(':') < 0) {
			SSLParameters parameters = engine.getSSLParameters();
			List<SNIServerName> names = new ArrayList<>();
			names.add(new SNIHostName(serverName));
			parameters.setServerNames(names);
			engine.setSSLParameters(parameters);
		}
		engine.beginHandshake();
		return new Session(engine, recorder);
	}

	public static Session server(byte[] pkcs12, String password) throws Exception {
		KeyStore store = KeyStore.getInstance("PKCS12");
		store.load(new ByteArrayInputStream(pkcs12), password.toCharArray());
		KeyManagerFactory keys = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm());
		keys.init(store, password.toCharArray());
		Recorder recorder = new Recorder();
		SSLContext context = SSLContext.getInstance("TLS");
		context.init(keys.getKeyManagers(), new TrustManager[] {recorder}, null);
		SSLEngine engine = context.createSSLEngine();
		engine.setUseClientMode(false);
		engine.beginHandshake();
		return new Session(engine, recorder);
	}

	public static byte[] identityHash(byte[] pkcs12, String password) throws Exception {
		KeyStore store = KeyStore.getInstance("PKCS12");
		store.load(new ByteArrayInputStream(pkcs12), password.toCharArray());
		for (String alias : Collections.list(store.aliases())) {
			if (!store.isKeyEntry(alias)) {
				continue;
			}
			Certificate certificate = store.getCertificate(alias);
			if (certificate != null) {
				return MessageDigest.getInstance("SHA-256").digest(certificate.getEncoded());
			}
		}
		throw new IOException("PKCS #12 data has no certificate with private key");
	}
}
