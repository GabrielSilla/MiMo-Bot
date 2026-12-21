using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Brobot.Connection;

namespace Brobot.Sender;

/// <summary>
/// CHAT da placa CYD: a placa nao consegue abrir as conexoes seguras das APIs
/// de IA (memoria e certificados), entao manda a pergunta para ca e mostra a
/// resposta. Protocolo (ver BrobotCore/include/CydChat.h):
///   placa -> Sender:  CHAT ASK &lt;groq|claude&gt; &lt;chave&gt; &lt;pergunta&gt;
///   Sender -> placa:  CHAT PART &lt;pedaco&gt; (ate 200 bytes cada), CHAT END,
///                     ou CHAT ERR &lt;texto&gt;
/// A chave vem da placa a cada pergunta e nunca e gravada nem registrada aqui.
/// A memoria curta (a ultima pergunta e resposta) fica so neste processo.
/// </summary>
internal sealed class PeemoChat
{
    private const string GroqModel = "openai/gpt-oss-20b";
    private const string ClaudeModel = "claude-haiku-5-5";
    private const string SystemPrompt =
        "Voce e o Peemo, um robozinho de mesa simpatico. Responda em portugues do Brasil, " +
        "em no maximo 3 frases curtas (ate 350 caracteres), texto simples, sem markdown, listas ou emojis.";
    // Protocol.cpp na placa le linhas de ate 264 bytes: "CHAT PART " + 200 cabe.
    private const int ChunkBytes = 200;
    private const int MaxAnswerBytes = 1400;

    private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(40) };

    private readonly BrobotConnection _connection;
    private readonly Action<string> _log;
    private readonly object _historyLock = new();
    private string? _lastProvider, _lastQuestion, _lastAnswer;
    private int _busy;

    public PeemoChat(BrobotConnection connection, Action<string> log)
    {
        _connection = connection;
        _log = log;
    }

    /// <summary>Chamado para cada linha vinda da placa (thread de leitura).</summary>
    public void OnLine(string line)
    {
        if (!line.StartsWith("CHAT ASK ", StringComparison.Ordinal))
        {
            return;
        }
        string[] parts = line["CHAT ASK ".Length..].Split(' ', 3);
        if (parts.Length < 3 || string.IsNullOrWhiteSpace(parts[2]))
        {
            Send("CHAT ERR Pergunta incompleta.");
            return;
        }
        bool groq = parts[0] != "claude";
        string key = parts[1];
        string question = parts[2].Trim();
        if (Interlocked.Exchange(ref _busy, 1) == 1)
        {
            Send("CHAT ERR Ainda respondendo a anterior, espere um pouco.");
            return;
        }
        _ = Task.Run(async () =>
        {
            try
            {
                var started = DateTime.Now;
                string answer = await AskAsync(groq, key, question);
                _log($"[chat] {(groq ? "groq" : "claude")} respondeu em {(DateTime.Now - started).TotalMilliseconds:F0} ms");
                SendAnswer(answer);
            }
            catch (Exception ex)
            {
                _log($"[chat] erro: {ex.GetType().Name}: {ex.Message}");
                Send("CHAT ERR " + OneLine(ex is TaskCanceledException
                    ? "A IA demorou demais. Tente de novo."
                    : "Erro de rede no notebook: " + ex.Message));
            }
            finally
            {
                Interlocked.Exchange(ref _busy, 0);
            }
        });
    }

    private async Task<string> AskAsync(bool groq, string key, string question)
    {
        string provider = groq ? "groq" : "claude";
        var messages = new JsonArray();
        lock (_historyLock)
        {
            if (_lastProvider == provider && _lastQuestion != null && _lastAnswer != null)
            {
                messages.Add(new JsonObject { ["role"] = "user", ["content"] = _lastQuestion });
                messages.Add(new JsonObject { ["role"] = "assistant", ["content"] = _lastAnswer });
            }
        }
        messages.Add(new JsonObject { ["role"] = "user", ["content"] = question });

        using var request = new HttpRequestMessage(HttpMethod.Post,
            groq ? "https://api.groq.com/openai/v1/chat/completions" : "https://api.anthropic.com/v1/messages");
        JsonObject body;
        if (groq)
        {
            messages.Insert(0, new JsonObject { ["role"] = "system", ["content"] = SystemPrompt });
            body = new JsonObject
            {
                ["model"] = GroqModel,
                ["max_completion_tokens"] = 1024,
                ["reasoning_effort"] = "low",
                ["include_reasoning"] = false,
                ["messages"] = messages,
            };
            request.Headers.TryAddWithoutValidation("Authorization", "Bearer " + key);
        }
        else
        {
            body = new JsonObject
            {
                ["model"] = ClaudeModel,
                ["max_tokens"] = 1024,
                ["output_config"] = new JsonObject { ["effort"] = "low" },
                ["system"] = SystemPrompt,
                ["messages"] = messages,
            };
            request.Headers.TryAddWithoutValidation("x-api-key", key);
            request.Headers.TryAddWithoutValidation("anthropic-version", "2026-10-21");
        }
        request.Content = new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json");

        using HttpResponseMessage response = await Http.SendAsync(request);
        string text = await response.Content.ReadAsStringAsync();
        int code = (int)response.StatusCode;
        if (code != 200)
        {
            _log($"[chat] {provider} HTTP {code}");
            return code switch
            {
                401 or 403 => "Erro: chave da API invalida.",
                429 => groq ? "Erro: limite gratis do Groq atingido. Tente mais tarde." : "Erro: limite atingido, tente mais tarde.",
                529 or 503 or 502 or 500 => "Erro: servico da IA ocupado, tente de novo.",
                _ => "Erro " + code + ErrorMessage(text),
            };
        }

        string answer = groq ? GroqText(text) : ClaudeText(text);
        if (answer.Length == 0)
        {
            return "Erro: resposta vazia.";
        }
        lock (_historyLock)
        {
            _lastProvider = provider;
            _lastQuestion = question;
            _lastAnswer = answer.Length > 600 ? answer[..600] : answer;
        }
        return answer;
    }

    private static string GroqText(string json)
    {
        using JsonDocument doc = JsonDocument.Parse(json);
        if (doc.RootElement.TryGetProperty("choices", out JsonElement choices) && choices.GetArrayLength() > 0
            && choices[0].TryGetProperty("message", out JsonElement message)
            && message.TryGetProperty("content", out JsonElement content) && content.ValueKind == JsonValueKind.String)
        {
            return content.GetString()!.Trim();
        }
        return "";
    }

    private static string ClaudeText(string json)
    {
        using JsonDocument doc = JsonDocument.Parse(json);
        JsonElement root = doc.RootElement;
        if (root.TryGetProperty("stop_reason", out JsonElement stop) && stop.GetString() == "refusal")
        {
            return "Desculpe, nao posso responder isso.";
        }
        var sb = new StringBuilder();
        if (root.TryGetProperty("content", out JsonElement blocks))
        {
            foreach (JsonElement block in blocks.EnumerateArray())
            {
                if (block.TryGetProperty("type", out JsonElement type) && type.GetString() == "text"
                    && block.TryGetProperty("text", out JsonElement t))
                {
                    sb.Append(t.GetString());
                }
            }
        }
        return sb.ToString().Trim();
    }

    private static string ErrorMessage(string json)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            if (doc.RootElement.TryGetProperty("error", out JsonElement error)
                && error.TryGetProperty("message", out JsonElement message))
            {
                return ": " + message.GetString();
            }
        }
        catch (JsonException)
        {
        }
        return "";
    }

    private static string OneLine(string text)
    {
        var sb = new StringBuilder(text.Length);
        foreach (char c in text)
        {
            sb.Append(char.IsControl(c) ? ' ' : c);
        }
        string s = sb.ToString();
        while (s.Contains("  ", StringComparison.Ordinal))
        {
            s = s.Replace("  ", " ", StringComparison.Ordinal);
        }
        return s.Trim();
    }

    /// <summary>Manda a resposta em pedacos que cabem na linha da placa, sem cortar letras.</summary>
    private void SendAnswer(string answer)
    {
        string text = OneLine(answer);
        var chunk = new StringBuilder();
        int chunkBytes = 0, totalBytes = 0;
        foreach (Rune rune in text.EnumerateRunes())
        {
            int n = rune.Utf8SequenceLength;
            if (totalBytes + n > MaxAnswerBytes)
            {
                break;
            }
            if (chunkBytes + n > ChunkBytes)
            {
                Send("CHAT PART " + chunk);
                chunk.Clear();
                chunkBytes = 0;
            }
            chunk.Append(rune.ToString());
            chunkBytes += n;
            totalBytes += n;
        }
        if (chunk.Length > 0)
        {
            Send("CHAT PART " + chunk);
        }
        Send("CHAT END");
    }

    private void Send(string line)
    {
        if (_connection.IsConnected)
        {
            _connection.SendCommand(line);
        }
    }
}
