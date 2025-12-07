# STR Project - Sistema de Comunicação CAN com Gateway

Sistema distribuído baseado em ESP32 que implementa uma rede CAN (Controller Area Network) com múltiplos nós e um gateway que faz a ponte entre a rede CAN e um servidor HTTP via Wi-Fi.

## 📋 Índice

- [Visão Geral](#visão-geral)
- [Arquitetura](#arquitetura)
- [Requisitos](#requisitos)
- [Configuração](#configuração)
- [Estrutura do Projeto](#estrutura-do-projeto)
- [Compilação e Upload](#compilação-e-upload)
- [Configuração dos Nós](#configuração-dos-nós)
- [Protocolo CAN](#protocolo-can)
- [Uso](#uso)
- [Troubleshooting](#troubleshooting)

## 🎯 Visão Geral

Este projeto implementa um sistema de monitoramento e controle distribuído usando comunicação CAN. O sistema é composto por:

- **Nó 1**: Sensores de temperatura e pressão com controle de válvulas
- **Nó 2**: Monitoramento de motores e rotação (RPM)
- **Nó 5**: Gateway que conecta a rede CAN ao servidor HTTP via Wi-Fi

### Características Principais

- Comunicação CAN a 1 Mbps
- Sistema multitarefa com FreeRTOS
- Recuperação automática de erros no barramento CAN
- Gateway HTTP para integração com servidor remoto
- Controle remoto de válvulas e motores
- Logs detalhados para debug

## 🏗️ Arquitetura

```
┌─────────────┐     CAN Bus      ┌─────────────┐
│   Nó 1      │◄─────────────────►│   Nó 2      │
│ Sensores    │                   │ Motores     │
│ Válvulas    │                   │ RPM         │
└─────────────┘                   └─────────────┘
       ▲                                  ▲
       │                                  │
       └──────────┬───────────────────────┘
                  │
                  ▼
          ┌─────────────┐
          │   Nó 5      │
          │  Gateway    │
          │ CAN ↔ HTTP  │
          └─────────────┘
                  │
                  │ Wi-Fi
                  ▼
          ┌─────────────┐
          │  Servidor   │
          │   HTTP      │
          └─────────────┘
```

## 📦 Requisitos

### Hardware

- **ESP32** (qualquer variante com suporte a TWAI/CAN)
- **Transceiver CAN** (ex: MCP2551, SN65HVD230)
- **Resistores de terminação CAN** (120Ω nas extremidades do barramento)
- **Cabo CAN** (par trançado)

### Software

- **ESP-IDF v5.5.1** ou superior
- **Python 3.8+** (para ferramentas do ESP-IDF)
- **CMake 3.5+**
- **Git**

### Conexões Físicas

Todos os nós usam os mesmos pinos GPIO para CAN:
- **TX_GPIO**: GPIO 21
- **RX_GPIO**: GPIO 22

**Importante**: Conecte os transceivers CAN ao barramento comum e adicione resistores de terminação de 120Ω nas extremidades do barramento.

## ⚙️ Configuração

### 1. Instalação do ESP-IDF

Siga a [documentação oficial do ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/get-started/) para instalar o framework.

Resumo rápido:
```bash
mkdir -p ~/esp
cd ~/esp
git clone --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32
. ./export.sh
```

### 2. Configuração do Projeto

Clone ou navegue até o diretório do projeto:
```bash
cd str-project
```

### 3. Configuração do Menuconfig (Opcional)

Para ajustar configurações avançadas:
```bash
idf.py menuconfig
```

Principais configurações disponíveis:
- **Component config → FreeRTOS**: Configurações de tasks e memória
- **Component config → Driver → TWAI**: Configurações do driver CAN
- **Component config → Wi-Fi**: Configurações de Wi-Fi (para Nó 5)

## 📁 Estrutura do Projeto

```
str-project/
├── CMakeLists.txt          # Configuração principal do CMake
├── sdkconfig               # Configurações do ESP-IDF
├── main/
│   ├── CMakeLists.txt      # Configuração do componente main
│   └── main.c              # Código principal (substituir conforme o nó)
├── nodes/
│   ├── no1.c               # Código do Nó 1 (Sensores)
│   ├── no2.c               # Código do Nó 2 (Motores)
│   ├── no5.c               # Código do Nó 5 (Gateway simples)
│   └── no5-recebe2nos.c    # Código do Nó 5 (Gateway multi-nó)
└── build/                  # Arquivos de build (gerado automaticamente)
```

## 🔨 Compilação e Upload

### Selecionando o Nó

Para compilar um nó específico, você precisa copiar o arquivo correspondente de `nodes/` para `main/main.c`:

#### Nó 1 - Sensores
```bash
cp nodes/no1.c main/main.c
```

#### Nó 2 - Motores
```bash
cp nodes/no2.c main/main.c
```

#### Nó 5 - Gateway (versão simples)
```bash
cp nodes/no5.c main/main.c
```

#### Nó 5 - Gateway (versão multi-nó)
```bash
cp nodes/no5-recebe2nos.c main/main.c
```

### Compilação

```bash
idf.py build
```

### Upload

Conecte o ESP32 via USB e execute:
```bash
idf.py -p /dev/ttyUSB0 flash
```

Substitua `/dev/ttyUSB0` pela porta serial do seu sistema:
- **Linux**: `/dev/ttyUSB0`, `/dev/ttyACM0`
- **macOS**: `/dev/cu.usbserial-*`
- **Windows**: `COM3`, `COM4`, etc.

### Monitoramento Serial

Para ver os logs em tempo real:
```bash
idf.py -p /dev/ttyUSB0 monitor
```

Para compilar, fazer upload e monitorar em um único comando:
```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

Pressione `Ctrl+]` para sair do monitor.

## 🔧 Configuração dos Nós

### Nó 1 - Sensores e Válvulas

**Função**: Monitora temperatura e pressão, controla válvulas via comandos CAN.

**Características**:
- Envia dados de sensores apenas quando as válvulas estão ativas
- Recebe comandos de válvulas via CAN ID `0x501`
- Gera dados simulados (temperatura: 15-45°C, pressão: 0.5-9.95 bar)

**IDs CAN**:
- `0x101`: Temperatura (float, 4 bytes)
- `0x102`: Pressão (float, 4 bytes)
- `0x103`: Status das válvulas (2 bytes: V1, V2)
- `0x501`: Comando de válvulas (recebido, 2 bytes: V1, V2)

**Parâmetros**:
- Intervalo entre mensagens: 50ms
- Intervalo entre ciclos: 2000ms
- Timeout de transmissão: 500ms
- Tentativas de retry: 3

### Nó 2 - Motores

**Função**: Monitora rotação dos motores (RPM) e recebe comandos de liga/desliga.

**Características**:
- Envia RPM dos motores continuamente
- Recebe comandos de motores via CAN ID `0x502`
- Gera dados simulados (RPM: 800-3000 quando ligado)

**IDs CAN**:
- `0x201`: RPM Motor 1 (uint16, 2 bytes, little-endian)
- `0x202`: RPM Motor 2 (uint16, 2 bytes, little-endian)
- `0x203`: Status dos motores (2 bytes: M1, M2)
- `0x502`: Comando de motores (recebido, 2 bytes: M1, M2)

**Parâmetros**:
- Intervalo entre mensagens: 50ms
- Intervalo entre ciclos: 1000ms
- Timeout de transmissão: 500ms
- Tentativas de retry: 3

### Nó 5 - Gateway CAN ↔ HTTP

**Função**: Faz a ponte entre a rede CAN e um servidor HTTP via Wi-Fi.

**Características**:
- Recebe dados dos nós CAN (Nó 1 e/ou Nó 2)
- Envia dados para servidor HTTP via POST
- Busca comandos do servidor via GET
- Retransmite comandos para os nós via CAN

**Configuração Wi-Fi** (editar no código):
```c
#define WIFI_SSID           "larcos"
#define WIFI_PASSWORD       "12345678"
#define SERVER_IP           "18.116.33.88"
#define SERVER_PORT         3000
```

**Endpoints HTTP**:
- `GET /api/comando`: Busca comandos do servidor
  - Retorna JSON: `{"valvula1":true/false, "valvula2":true/false}`
- `POST /api/dados`: Envia dados dos sensores
  - Envia JSON: `{"temperatura":25.5, "pressao":1.2}`

**IDs CAN** (versão simples - apenas Nó 1):
- Recebe: `0x101` (temperatura), `0x102` (pressão)
- Envia: `0x501` (comando válvulas)

**IDs CAN** (versão multi-nó):
- Recebe: `0x101`, `0x102` (Nó 1), `0x201`, `0x202` (Nó 2)
- Envia: `0x501` (comando válvulas), `0x502` (comando motores)

**Parâmetros**:
- Intervalo de envio de dados: 5000ms
- Intervalo de busca de comandos: 1000ms
- Timeout HTTP: 5000ms

## 📡 Protocolo CAN

### Configuração do Barramento

- **Velocidade**: 1 Mbps
- **Modo**: Normal (não loopback)
- **Filtros**: Aceita todas as mensagens
- **Tamanho das filas**: TX=10, RX=10 (ou conforme configuração)

### Formato das Mensagens

Todas as mensagens seguem o padrão CAN 2.0:
- **Identifier**: 11 bits (standard frame)
- **DLC**: 0-8 bytes
- **Data**: Little-endian para valores numéricos

### Tabela de IDs CAN

| ID      | Origem | Descrição                    | Formato              |
|---------|--------|------------------------------|----------------------|
| `0x101` | Nó 1   | Temperatura                  | float (4 bytes)      |
| `0x102` | Nó 1   | Pressão                      | float (4 bytes)      |
| `0x103` | Nó 1   | Status das válvulas          | 2 bytes (V1, V2)     |
| `0x201` | Nó 2   | RPM Motor 1                  | uint16 (2 bytes)     |
| `0x202` | Nó 2   | RPM Motor 2                  | uint16 (2 bytes)     |
| `0x203` | Nó 2   | Status dos motores           | 2 bytes (M1, M2)     |
| `0x501` | Nó 5   | Comando válvulas (para Nó 1) | 2 bytes (V1, V2)     |
| `0x502` | Nó 5   | Comando motores (para Nó 2)  | 2 bytes (M1, M2)     |

## 🚀 Uso

### 1. Preparação do Hardware

1. Conecte os transceivers CAN aos ESP32s
2. Conecte todos os transceivers ao barramento CAN comum
3. Adicione resistores de terminação de 120Ω nas extremidades do barramento
4. Alimente todos os nós

### 2. Configuração Inicial

1. Configure o Nó 5 com as credenciais Wi-Fi corretas
2. Verifique se o servidor HTTP está acessível
3. Compile e faça upload de cada nó no seu respectivo ESP32

### 3. Sequência de Inicialização

1. **Inicie o Nó 5** (Gateway) primeiro
2. Aguarde a conexão Wi-Fi
3. **Inicie os Nós 1 e 2**
4. Verifique os logs para confirmar comunicação CAN

### 4. Monitoramento

Use o monitor serial para acompanhar:
- Logs de inicialização
- Mensagens CAN transmitidas/recebidas
- Status de conexão Wi-Fi (Nó 5)
- Erros e recuperações

## 🐛 Troubleshooting

### Problema: Nó não inicia

**Solução**:
- Verifique as conexões de hardware
- Confirme que o ESP-IDF está configurado corretamente
- Verifique os logs de erro no monitor serial

### Problema: Erro ao instalar driver CAN

**Solução**:
- Verifique se os pinos GPIO estão corretos
- Confirme que não há conflito com outros periféricos
- Verifique o `sdkconfig` para configurações do TWAI

### Problema: Mensagens CAN não são recebidas

**Solução**:
- Verifique as conexões do barramento CAN
- Confirme que há resistores de terminação (120Ω)
- Verifique se a velocidade está configurada corretamente (1 Mbps)
- Use um analisador CAN para verificar o tráfego no barramento

### Problema: Nó 5 não conecta ao Wi-Fi

**Solução**:
- Verifique as credenciais Wi-Fi no código
- Confirme que o SSID e senha estão corretos
- Verifique a força do sinal Wi-Fi
- Aumente o timeout de conexão se necessário

### Problema: Erro de comunicação HTTP

**Solução**:
- Verifique se o servidor está acessível
- Confirme o IP e porta do servidor
- Verifique se o firewall não está bloqueando
- Teste a conectividade com `ping` ou `curl`

### Problema: Bus OFF no barramento CAN

**Solução**:
- O sistema tem recuperação automática, mas verifique:
  - Conexões do barramento
  - Resistores de terminação
  - Qualidade do cabo CAN
  - Interferências elétricas

### Logs Úteis

Os logs usam tags específicas para cada nó:
- `NO1`: Nó 1 (Sensores)
- `NO2`: Nó 2 (Motores)
- `NO5`: Nó 5 (Gateway)
- `NO5_GW`: Nó 5 (Gateway multi-nó)

Use filtros no monitor:
```bash
idf.py monitor --print-filter="NO1:* NO2:* NO5:*"
```

## 📝 Notas Adicionais

### Segurança

- **Não exponha credenciais Wi-Fi** em código de produção
- Use variáveis de ambiente ou NVS para armazenar credenciais
- Considere usar HTTPS para comunicação HTTP

### Performance

- O sistema usa FreeRTOS com prioridades de tasks
- Tasks de recepção têm prioridade alta (10)
- Tasks de envio têm prioridade normal (5)
- Ajuste os tamanhos de stack conforme necessário

### Extensões Futuras

- Adicionar mais nós ao sistema
- Implementar autenticação HTTP
- Adicionar criptografia nas mensagens CAN
- Implementar OTA (Over-The-Air) updates
- Adicionar interface web local

## 📄 Licença

Este projeto é fornecido como está, para fins educacionais e de desenvolvimento.

## 👥 Contribuições

Contribuições são bem-vindas! Sinta-se à vontade para abrir issues ou pull requests.

---

**Desenvolvido com ESP-IDF e FreeRTOS**
